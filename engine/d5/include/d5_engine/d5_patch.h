// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Michi71
//
// The two levels above a voice, as the D-50 arranges them:
//
//   Patch ─┬─ Tone (Upper) ─ voices ─ equalizer ─ chorus ─┐
//          └─ Tone (Lower) ─ voices ─ equalizer ─ chorus ─┴─ reverb ─ out
//
// A tone is what the panel edits: two partials, a structure, LFOs, and its
// own equalizer and chorus. A patch pairs two of them and adds the reverb.
// Voice allocation lives here too, because the D-50's polyphony is counted in
// partial pairs: sixteen for a single tone, eight each when both play.
#pragma once

#include <cstdint>

#include "d5_engine/d5_effects.h"
#include "d5_engine/d5_hot.h"
#include "d5_engine/d5_voice.h"

namespace d5 {

struct ToneSpec {
    VoiceSpec voice{};
    EqSpec eq{};
    ChorusSpec chorus{};
    float level = 1.0f;
};

// One tone: its voices, then its two insert effects.
template <int kVoices = 8>
class Tone {
public:
    // How many of this tone's slots the key mode grants it. Voices past
    // the limit keep sounding until their release ends -- the render walks
    // every slot regardless, so a mode change never cuts a held note.
    void set_voice_limit(int n) {
        limit_ = n < 1 ? 1 : (n > kVoices ? kVoices : n);
        refill_free_list();
    }

    void configure(const ToneSpec& spec, float sample_rate) {
        spec_ = spec;
        sr_ = sample_rate;
        eq_.configure(spec.eq, sample_rate);
        chorus_.configure(spec.chorus, sample_rate);
        tail_step_ = 1.0f / (0.004f * sample_rate);   // 4 ms old-tail fade
        onset_step_ = 1.0f / (0.002f * sample_rate); // 2 ms new-voice fade-in
        for (int i = 0; i < kVoices; ++i) {
            tail_on_[i] = false;
            tail_gain_[i] = 0.0f;
            onset_[i] = 1.0f;
        }
        // The tone's three LFOs are single shared instances -- the D-50's
        // 97.66-Hz tick walks one phase word per LFO per tone (IC25
        // 0x1508-0x160D), so a chord vibrates coherently and a legato note
        // joins the running wobble. They free-run from here on.
        for (int i = 0; i < 3; ++i) {
            lfo_[i].start(spec.voice.lfo[i], sample_rate, 0x9E3779B9u * (i + 1));
        }
    }

    // New parameters for a tone that is already sounding: specs replaced,
    // filter coefficients retuned, chorus settings handed over -- but no
    // delay line cleared and no LFO phase restarted. This is what an editor
    // sending a parameter every few milliseconds needs; configure() would
    // click on every one of them.
    void reconfigure(const ToneSpec& spec) {
        // Only touch a filter/LFO when its parameter actually moved. A macro
        // edit runs this on every knob tick; re-running the EQ's pow/tan/cos
        // and the chorus rate's pow for an unchanged value was pure work.
        const EqSpec old_eq = spec_.eq;
        const ChorusSpec old_ch = spec_.chorus;
        spec_ = spec;
        if (old_eq.low_freq != spec.eq.low_freq ||
            old_eq.low_gain_db != spec.eq.low_gain_db ||
            old_eq.high_freq != spec.eq.high_freq ||
            old_eq.high_q != spec.eq.high_q ||
            old_eq.high_gain_db != spec.eq.high_gain_db) {
            eq_.retune(spec.eq, sr_);
        }
        if (old_ch.type != spec.chorus.type) chorus_.set_type(spec.chorus.type);
        if (old_ch.rate != spec.chorus.rate) chorus_.set_rate(spec.chorus.rate);
        if (old_ch.depth != spec.chorus.depth) chorus_.set_depth(spec.chorus.depth);
        if (old_ch.balance != spec.chorus.balance) chorus_.set_balance(spec.chorus.balance);
    }

    // Returns false when the pool had nothing to give and the note was
    // dropped -- the caller uses that to leave everything else alone too.
    void start_tail(int slot) {
        if (!voices_[slot].active()) return;
        tail_[slot] = voices_[slot];
        tail_on_[slot] = true;
        tail_gain_[slot] = 1.0f;
    }

    bool note_on(int note, float velocity) {
        // The slot comes off a free list, first in first out -- the D-50
        // keeps one per tone at 0xC330/0xC338, entries holding slot+1 with
        // zero for empty, and a note-on pops its head (0x2DA1 called from
        // 0x2B6F). A key-up appends its slot back immediately (0x2B8C ->
        // 0x63B9 -> 0x2DC5), before the release has finished, so the next
        // note lands on the slot that was released longest ago and cuts
        // whatever tail it still had. And when the head is zero the
        // firmware simply raises its no-voice flag and starts nothing:
        // the machine drops the new note rather than stealing a held one.
        //
        // This runs BEFORE the LFO work: the note-transition handler
        // builds its masks from the slots that actually took a note, so a
        // dropped note is invisible to it -- no phase reset, no delay
        // restart, nothing.
        const bool from_silence = !sounding();
        // Same-note retrigger mode ("Voice Steal"). Instead of taking a new
        // slot and letting the old release tail ring underneath (which can
        // stack up and can beat against the new copy), the previous released
        // tail is faded out over a few ms while the new note starts on a
        // DIFFERENT slot. The fade is applied only to the old voice; the new
        // voice's attack is untouched. Off by default.
        int slot = -1;
        if (same_note_reuse_) {
            // Only a RELEASED slot is eligible (freed_ == in the free list).
            // A key still down, or one held by a sustain/sostenuto pedal, is
            // never taken, so Voice Steal cannot cut a held/sustained note.
            int victims[kVoices];
            int nv = 0;
            for (int i = 0; i < kVoices; ++i) {
                if (freed_[i] && active_[i] && note_[i] == note) victims[nv++] = i;
            }
            if (nv > 0) {
                for (int k = 0; k < nv; ++k) {
                    voices_[victims[k]].quick_release(4.0f);   // declick fade
                    remove_from_free_list(victims[k]);
                }
                if (q_count_ > 0) {
                    // Crossfade: start the new note on some other free slot,
                    // then let the fading tails rejoin the pool as usual.
                    slot = free_q_[q_head_];
                    q_head_ = (q_head_ + 1) % kVoices;
                    --q_count_;
                    for (int k = 0; k < nv; ++k) {
                        free_q_[(q_head_ + q_count_) % kVoices] =
                            static_cast<uint8_t>(victims[k]);
                        ++q_count_;
                        freed_[victims[k]] = true;
                    }
                } else {
                    // Pool completely full: re-voice the old tail in place.
                    slot = victims[0];
                    for (int k = 1; k < nv; ++k) {
                        free_q_[(q_head_ + q_count_) % kVoices] =
                            static_cast<uint8_t>(victims[k]);
                        ++q_count_;
                        freed_[victims[k]] = true;
                    }
                }
            }
        }
        if (slot < 0) {
            if (q_count_ == 0) {
                // Cannot happen while note-offs arrive in pairs -- the pool
                // and the governor's limit are the same number. If a note-off
                // was ever lost and no finger is down, take the pool back.
                bool any_key = false;
                for (int i = 0; i < kVoices; ++i) any_key = any_key || key_[i];
                if (any_key) return false;
                refill_free_list();
            }
            slot = free_q_[q_head_];
            q_head_ = (q_head_ + 1) % kVoices;
            --q_count_;
        }
        freed_[slot] = false;
        shedding_[slot] = false;
        // Sync roles per the note-transition handler (EPROM 0x28FC-0x2991):
        // a tone going from silence to sounding restarts the phase and
        // delay of every LFO whose sync byte is nonzero (the 0x1655 loop
        // gates on [UP+3] != 0); mid-phrase, only LFO-1 may restart, and
        // only when its own byte is exactly 2 -- the KEY mode the panel
        // offers on LFO-1 alone (the gates at 0x2929/0x294E/0x2981 read
        // only C49C/C55C; a stray 2 on LFO-2/3 simply behaves as ON).
        if (from_silence) {
            for (int i = 0; i < 3; ++i) {
                if (spec_.voice.lfo[i].sync != 0) lfo_[i].retrigger();
            }
        } else if (spec_.voice.lfo[0].sync == 2) {
            lfo_[0].retrigger();
        }
        start_tail(slot);
        voices_[slot].bind_lfos(lfo_);
        voices_[slot].note_on(spec_.voice, note, velocity, sr_);
        if (poly_at_) voices_[slot].set_aftertouch(note_at_[note]);
        onset_[slot] = 0.0f;
        note_[slot] = note;
        active_[slot] = true;
        key_[slot] = true;
        age_[slot] = 0;
        for (int i = 0; i < kVoices; ++i) {
            if (i != slot && active_[i]) ++age_[i];
        }
        return true;
    }

    // cut: the solo modes replace the old note rather than release it --
    // Roland's D-50 VST drops it by 67 dB within 200 ms where our envelope
    // release still held it at -21; a 20 ms fade cannot click.
    void note_off(int note, bool cut = false) {
        for (int i = 0; i < kVoices; ++i) {
            // Keyed by the KEY, not by whether the voice still sounds:
            // the firmware's key array outlives the envelope, so a
            // percussive voice that fell silent under a held finger still
            // owns its slot until the finger lifts -- and still gives it
            // back when it does.
            if (!key_[i] || note_[i] != note) continue;
            key_[i] = false;
            if (active_[i]) {
                if (cut) voices_[i].quick_release();
                else voices_[i].note_off();
            }
            // The slot rejoins the pool at key-up, not when its release
            // ends -- that is what lets a fast passage keep taking voices
            // whose tails are still audible.
            if (!freed_[i]) {
                freed_[i] = true;
                free_q_[(q_head_ + q_count_) % kVoices] = static_cast<uint8_t>(i);
                ++q_count_;
            }
        }
    }

    void set_wheel(float w) {
        for (int i = 0; i < kVoices; ++i) voices_[i].set_wheel(w);
    }

    // Mono fold takes the left side, the L/MONO jack: the chorus wet is
    // anti-phase on the right, so a plain average would silence it.
    float D5_HOT(next)() {
        float l, r;
        next_stereo(l, r);
        return l;
    }

    // The tone's stereo image comes entirely from its chorus: the voice
    // sum and the EQ are a mono chain, and the chorus's two counter-swept
    // wet reads open the field (the chip's effect stage does the same job).
    void D5_HOT(next_stereo)(float& l, float& r) {
        // The shared LFOs walk every sample, silent or not -- the tick
        // engine's loop at 0x1508 runs unconditionally, which is why a
        // sync-off LFO never waits for a key.
        lfo_[0].next();
        lfo_[1].next();
        lfo_[2].next();
        float sum = 0.0f;
        for (int i = 0; i < kVoices; ++i) {
            if (!active_[i]) continue;
            float v = voices_[i].next();
            if (onset_[i] < 1.0f) {
                v *= onset_[i];
                onset_[i] += onset_step_;
                if (onset_[i] > 1.0f) onset_[i] = 1.0f;
            }
            sum += v;
            if (!voices_[i].active()) active_[i] = false;
        }
        for (int i = 0; i < kVoices; ++i) {
            if (!tail_on_[i]) continue;
            sum += tail_[i].next() * tail_gain_[i];
            tail_gain_[i] -= tail_step_;
            if (tail_gain_[i] <= 0.0f) {
                tail_gain_[i] = 0.0f;
                tail_on_[i] = false;
            }
        }
        chorus_.process(eq_.process(sum), l, r);
        l *= spec_.level;
        r *= spec_.level;
    }

    // Drop every voice without touching the effects. configure() has already
    // reset the EQ and chorus state, so a patch load does not need to clear
    // them a second time.
    void reset_voices() {
        for (int i = 0; i < kVoices; ++i) {
            active_[i] = false;
            key_[i] = false;
            note_[i] = -1;
            age_[i] = 0;
            tail_on_[i] = false;
            tail_gain_[i] = 0.0f;
            onset_[i] = 1.0f;
        }
        refill_free_list();
    }

    // Stop everything at once and wipe what the effects still hold. Not a
    // performance action -- there is no panel button for it -- but the boot
    // benchmark needs it: it plays a chord to time the render, and while
    // its samples go to a scratch buffer, the chorus and reverb lines keep
    // what they were fed. Without this the instrument sings a little by
    // itself once the real output starts.
    void silence() {
        reset_voices();
        eq_.configure(spec_.eq, sr_);            // both clear their state
        chorus_.configure(spec_.chorus, sr_);
    }

    bool sounding() const {
        for (int i = 0; i < kVoices; ++i) {
            if (active_[i]) return true;
        }
        return false;
    }

    // Diagnostic: how many slots are actually rendering right now.
    int voices_sounding() const {
        int n = 0;
        for (int i = 0; i < kVoices; ++i) n += active_[i] ? 1 : 0;
        return n;
    }

    // CPU governor: retire the tail that has been ringing longest, i.e.
    // the oldest voice whose key is already up. Returns false when every
    // sounding voice is still under a finger -- those are never touched,
    // because cutting a note the player is holding is the one thing worse
    // than an underrun.
    bool shed_oldest_tail() {
        int victim = -1;
        for (int i = 0; i < kVoices; ++i) {
            // Skipping the ones already fading is the whole point: a voice
            // stays the oldest tail for the length of its fade, so without
            // this flag the governor re-picks it every block, restarts the
            // fade from its lower level each time, and nothing ever
            // actually stops. That was 500 sheds and no relief.
            if (!active_[i] || key_[i] || shedding_[i]) continue;
            if (victim < 0 || age_[i] > age_[victim]) victim = i;
        }
        if (victim < 0) return false;
        voices_[victim].quick_release();
        shedding_[victim] = true;
        return true;
    }

    // Diagnostic handles for the host-side LFO sync test: the shared LFO's
    // phase and its delay/fade gate, like Voice::glide_offset_semitones().
    float lfo_phase(int i) const { return lfo_[(i < 0 || i > 2) ? 0 : i].phase(); }
    float lfo_gate(int i) const { return lfo_[(i < 0 || i > 2) ? 0 : i].gate(); }

    // Live edits that must not interrupt sounding notes.
    void set_level(float v) { spec_.level = v; }
    void set_chorus_balance(float b) { chorus_.set_balance(b); }
    void set_chorus_type(int t) { spec_.chorus.type = t; chorus_.set_type(t); }
    void set_chorus_rate(float r) { spec_.chorus.rate = r; chorus_.set_rate(r); }
    void set_chorus_depth(float d) { spec_.chorus.depth = d; chorus_.set_depth(d); }
    void set_eq(const EqSpec& e) { spec_.eq = e; eq_.retune(e, sr_); }
    const EqSpec& eq() const { return spec_.eq; }
    void set_master_cents(float c) { spec_.voice.master_cents = c; }
    void set_bend_semis(float st) {
        for (int i = 0; i < kVoices; ++i) voices_[i].set_bend_semis(st);
    }
    void set_aftertouch(float a) {
        poly_at_ = false;
        for (int i = 0; i < kVoices; ++i) voices_[i].set_aftertouch(a);
    }

    void set_note_aftertouch(int note, float a) {
        if (note < 0 || note > 127) return;
        poly_at_ = true;
        note_at_[note] = a;
        for (int i = 0; i < kVoices; ++i)
            if (active_[i] && note_[i] == note) voices_[i].set_aftertouch(a);
    }

    // Panel "Voice Mode": on = a retrigger of the same note re-voices its own
    // slot (no release tails stacking under the new attack); off = the
    // original overlapping-tail behaviour.
    void set_same_note_reuse(bool on) { same_note_reuse_ = on; }

    // CC65/CC5 override the patch's portamento while it plays; the mode
    // stays the patch's, so this can only quiet a tone the patch excluded,
    // never add one.
    void set_porta(bool sw, int time) {
        spec_.voice.porta_switch = sw;
        spec_.voice.porta_time = time;
        for (int i = 0; i < kVoices; ++i) voices_[i].set_porta(sw, time);
    }

private:
    ToneSpec spec_{};
    float sr_ = 32000.0f;
    Lfo lfo_[3]{};                  // the tone's shared three (see configure)
    // Pull one slot out of the free queue (keeping the others in order).
    // Used when a released voice is re-voiced in place for a same-note
    // retrigger, before it could be handed to a different note.
    void remove_from_free_list(int slot) {
        int w = 0;
        for (int k = 0; k < q_count_; ++k) {
            const int idx = (q_head_ + k) % kVoices;
            const int v = free_q_[idx];
            if (v != slot) {
                free_q_[(q_head_ + w) % kVoices] = static_cast<uint8_t>(v);
                ++w;
            }
        }
        q_count_ = w;
    }

    // The free list: slot numbers waiting to be handed out, oldest
    // release first. Slots outside the current limit simply never enter.
    void refill_free_list() {
        q_head_ = 0;
        q_count_ = 0;
        for (int i = 0; i < kVoices; ++i) { freed_[i] = false; shedding_[i] = false; }
        for (int i = 0; i < limit_ && i < kVoices; ++i) {
            if (key_[i]) continue;             // a finger still owns it
            free_q_[q_count_++] = static_cast<uint8_t>(i);
            freed_[i] = true;
        }
    }

    Voice voices_[kVoices]{};
    Voice tail_[kVoices]{};
    bool tail_on_[kVoices] = {};
    float tail_gain_[kVoices] = {};
    float tail_step_ = 1.0f;
    float onset_[kVoices] = {};
    float onset_step_ = 1.0f;
    bool same_note_reuse_ = false;  // panel "Voice Mode"
    int limit_ = kVoices;           // slots the key mode grants this tone
    uint8_t free_q_[kVoices] = {};
    int q_head_ = 0;
    int q_count_ = 0;
    bool freed_[kVoices] = {};      // slot is sitting in the free list
    bool key_[kVoices] = {};        // its key is still down
    bool shedding_[kVoices] = {};   // governor is already fading it out
    Equalizer eq_{};
    Chorus<> chorus_{};
    int note_[kVoices] = {};
    int age_[kVoices] = {};
    bool active_[kVoices] = {};
    float note_at_[128] = {};
    bool poly_at_ = false;
};

enum class KeyMode : uint8_t { kWhole = 0, kDual = 1, kSplit = 2 };

struct PatchSpec {
    ToneSpec upper{};
    ToneSpec lower{};
    KeyMode key_mode = KeyMode::kWhole;
    // The "-S" key modes (WHOL-S, DUAL-S, SEP-S) play monophonically: one
    // note at a time, the new note ends the old one's hold at once.
    bool solo = false;
    // The split solo modes (SPL-US, SPL-LS) hold one note per side only:
    // Roland's D-50 VST plays byte 5 as a split with a polyphonic Lower
    // and a monophonic Upper, byte 6 the other way round.
    bool solo_upper = false;
    bool solo_lower = false;
    int split_point = 60;         // panel "Split Point", C4 by default
    float balance = 0.5f;         // panel "Tone Balance", upper to lower
    // Panel "Bender Range", pb[26], 0..12 semitones. Patch-common: the
    // firmware copies it to both tone slots at load time (EPROM 0x5D60,
    // C59A -> FE04/FE0C) and lets an RPN-0 data entry overwrite it until
    // the next load (0x4E72, clamped to 12).
    int bend_range = 2;
    // Panel "Output Mode", pb[29], stored 0..3 for modes 1..4. Mode 1 mixes
    // both tones to both outputs with the reverb on both. Modes 2, 3 and 4
    // put the Upper tone on the right output and the Lower tone on the
    // left, each folded to its L/MONO signal -- Roland's D-50 VST, recorded
    // dry with one tone at a time, leaves the other channel digitally
    // silent in all three, and its Stereo Polysynth is exactly this: two
    // detuned tones hard left and right. They differ in the reverb feed
    // (EPROM page 2, mixer rows 0xB4C5 + 6*mode): modes 1 and 2 send both
    // tones at half, modes 3 and 4 send one tone at full and are each
    // other's mirror: the VST, recorded one tone at a time with the reverb
    // at 50, hangs the tail on the Upper's side in mode 3 and leaves the
    // Lower dry, so mode 3 sends the Upper and mode 4 the Lower.
    // The patch loader copies the byte to CD99 and rebuilds the mixer
    // (0x66BB -> 0xB4DD). Bank 1: Jazz Guitar Duo, Stereo Polysynth,
    // Picked Guitar Duo, Slap Bass n Brass and Pianissimo use mode 2.
    int output_mode = 0;
    ReverbSpec reverb{};
    float volume = 1.0f;
};

class Patch {
public:
    // Live edit: everything except the reverb's geometry, which only has to
    // be rebuilt when the TYPE changes -- and rebuilding it empties the
    // lines, so it happens only then.
    void reconfigure(const PatchSpec& spec) {
        const bool mode_changed = spec.key_mode != spec_.key_mode;
        const int old_type = spec_.reverb.type;
        spec_ = spec;
        upper_.reconfigure(spec.upper);
        lower_.reconfigure(spec.lower);
        if (spec.reverb.type != old_type) reverb_.configure(spec.reverb, sr_);
        else reverb_.set_balance(spec.reverb.balance);
        if (mode_changed) {
            upper_.set_voice_limit(spec.key_mode == KeyMode::kWhole ? 16 : 8);
            lower_.set_voice_limit(8);
        }
    }

    // Everything quiet, and the effect lines emptied (see Tone::silence).
    void silence() {
        upper_.silence();
        lower_.silence();
        pend_head_ = pend_count_ = 0;
        reverb_.configure(spec_.reverb, sr_);
        solo_note_[0] = solo_note_[1] = -1;
    }

    // Drop every voice and pending lower-tone event, but leave the effect
    // state alone. Used right after configure(), which has already reset the
    // EQ, chorus and reverb; calling silence() there cleared them all again.
    void reset_voices() {
        sat_hold_ = 0;
        upper_.reset_voices();
        lower_.reset_voices();
        pend_head_ = pend_count_ = 0;
        solo_note_[0] = solo_note_[1] = -1;
    }

    void configure(const PatchSpec& spec, float sample_rate) {
        spec_ = spec;
        sr_ = sample_rate;
        upper_.configure(spec.upper, sample_rate);
        lower_.configure(spec.lower, sample_rate);
        reverb_.configure(spec.reverb, sample_rate);
        // The sixteen-slot pool, cut the way the key mode cuts it: whole
        // gives all of them to the upper tone (the D-50's sixteen-note
        // polyphony), every other mode gives eight to each (its eight).
        upper_.set_voice_limit(spec.key_mode == KeyMode::kWhole ? 16 : 8);
        lower_.set_voice_limit(8);
    }

    void note_on(int note, float velocity) {
        // Solo modes: the D-50's -S family shares one voice; a new note
        // supersedes the held one. We release the previous note into its
        // release segment rather than cutting it -- close enough to the
        // steal that no factory patch tells them apart, and it cannot
        // click.
        bool sounded = false;
        switch (spec_.key_mode) {
            case KeyMode::kDual: {
                if (spec_.solo) solo_cut(0, note);
                const bool u = upper_.note_on(note, velocity);
                if (spec_.solo) solo_note_[0] = note;
                lower_later(note, velocity, true, spec_.solo);
                sounded = u || true;
                break;
            }
            case KeyMode::kSplit: {
                const int side = note >= spec_.split_point ? 0 : 1;
                const bool solo = side == 0 ? spec_.solo_upper : spec_.solo_lower;
                if (side == 0) {
                    if (solo) solo_cut(0, note);
                    sounded = upper_.note_on(note, velocity);
                    if (solo) solo_note_[0] = note;
                } else {
                    lower_later(note, velocity, true, solo);
                    sounded = true;
                }
                break;
            }
            case KeyMode::kWhole:
            default:
                if (spec_.solo) solo_cut(0, note);
                sounded = upper_.note_on(note, velocity);
                if (spec_.solo) solo_note_[0] = note;
                break;
        }
        // The gate and reverse reverbs time their wet envelope against the
        // note; a note the pool refused never reached the chip, so it must
        // not re-arm them either.
        if (sounded) reverb_.note_activity();
    }

    void note_off(int note) {
        upper_.note_off(note);
        if (note == solo_note_[0]) solo_note_[0] = -1;
        // A note can be released before its delayed lower tone has started.
        // Drop that queued note-on; otherwise the lower voice starts after
        // the key-up and has no matching note-off, and hangs until panic.
        cancel_pending_lower_on(note);
        lower_later(note, 0.0f, false, false);
    }

    // Mono fold is the L/MONO jack again: the left side as it ships. In the
    // split output modes the jack would carry only the Lower tone, so there
    // the fold sums both sides -- each tone is mono on its own side, nothing
    // anti-phase can cancel.
    float D5_HOT(next)() {
        float l, r;
        next_stereo(l, r);
        return (spec_.key_mode == KeyMode::kWhole || spec_.output_mode == 0) ? l : 0.5f * (l + r);
    }

    // Stereo: the tones keep their own left and right through the balance
    // weights into the reverb, whose two coprime networks take one side
    // each -- the chorus width of a tone survives into the room. The laws
    // themselves are unchanged from the mono path.
    void D5_HOT(next_stereo)(float& l, float& r) {
        ++clock_;
        if (pend_count_ != 0 && pending_[pend_head_].due == clock_) service_lower();
        // Tone balance per the firmware's mixer (bank code 0xB397): each
        // tone's factor is min(4*b, 255)/200 of its side, so the center
        // is 1.0 each and a full tilt reaches +2.1 dB on the loud side --
        // in whole mode both stay at 1.0 (the ROM forces factor 200).
        // Direction PROVEN: the copy routine at 0x686E feeds pb33's
        // factor into the gain words written to the upper tone's DSP
        // slots -- above 50 the upper tone wins.
        float uw = 1.0f, lw = 1.0f;
        if (spec_.key_mode != KeyMode::kWhole) {
            const float b = spec_.balance < 0 ? 0 : (spec_.balance > 1 ? 1 : spec_.balance);
            uw = 2.0f * b; if (uw > 1.275f) uw = 1.275f;
            lw = 2.0f * (1.0f - b); if (lw > 1.275f) lw = 1.275f;
        }
        float ul, ur, ll, lr;
        upper_.next_stereo(ul, ur);
        // Whole mode keys only the upper tone (see note_on), so a lower tone
        // with nothing sounding can only be running its LFOs, EQ and chorus
        // over silence. Skip it. The !sounding() guard keeps any live voice
        // or release tail audible if the key mode changes mid-note.
        if (spec_.key_mode == KeyMode::kWhole && !lower_.sounding()) {
            ll = 0.0f;
            lr = 0.0f;
        } else {
            lower_.next_stereo(ll, lr);
        }
        // Output mode gains, measured on Roland's D-50 VST with one tone at
        // a time (Stereo Polysynth and Arco Strings, dry): mode 1 puts each
        // tone at HALF amplitude on both outputs, modes 2 to 4 put each tone
        // at full amplitude on its own output -- 5.8 dB apart, the EPROM
        // mixer's rows 0x80 against 0xFF. A whole patch ignores the output
        // mode: both outputs, mode-1 level, in every mode. The reverb send
        // is both tones at half in modes 1 and 2 (rows 80 80) and one tone
        // at full in modes 3 and 4.
        const int om = spec_.key_mode == KeyMode::kWhole ? 0 : spec_.output_mode;
        if (om == 0) {
            const float xl = 0.5f * (ul * uw + ll * lw);
            const float xr = 0.5f * (ur * uw + lr * lw);
            reverb_.process(xl, xl, xr, l, r);
        } else {
            // Lower left, Upper right, each tone as its L/MONO signal. Mode
            // 2 sends both tones and its return reaches both outputs (the
            // VST puts the Upper's tail on the left at -48 dB, on the right
            // at -41). Modes 3 and 4 send one tone, and its return stays on
            // that tone's own side -- the other channel is digitally silent
            // in the VST -- while the other tone goes to its output dry.
            const float lo = ll * lw, up = ul * uw;
            if (om == 1) {
                reverb_.process(0.5f * (lo + up), lo, up, l, r);
            } else if (om == 2) {
                reverb_.process(up, 0.0f, up, l, r);
                l = lo;
            } else {
                reverb_.process(lo, lo, 0.0f, l, r);
                r = up;
            }
        }
        if (limiter_enabled_) {
            // Mark the patch saturator's active window for the host LED.
            // It sits before the master volume, so the final-output
            // detector alone cannot see it.
            constexpr float kSatKnee = 0.89125f;   // -1 dBFS
            if (std::fabs(l * spec_.volume) > kSatKnee ||
                std::fabs(r * spec_.volume) > kSatKnee) {
                sat_hold_ = 128;
            } else if (sat_hold_ > 0) {
                --sat_hold_;
            }
            l = saturate(l * spec_.volume);
            r = saturate(r * spec_.volume);
        } else {
            sat_hold_ = 0;
            l *= spec_.volume;
            r *= spec_.volume;
        }
    }

    // Sixteen voices plus a reverb tail can ask for more than full scale, and
    // a converter answers that with hard clipping. This stays linear below
    // -3 dB and bends smoothly above, so loud chords lose their peaks instead
    // of tearing.
    bool saturating() const { return sat_hold_ > 0; }
    bool limiterEnabled() const { return limiter_enabled_; }
    void setLimiterEnabled(bool on) {
        limiter_enabled_ = on;
        if (!on) sat_hold_ = 0;
    }

    static float saturate(float x) {
        constexpr float kKnee = 0.89125f; // -1 dBFS; do not colour normal levels
        const float a = x < 0.0f ? -x : x;
        if (a <= kKnee) return x;
        const float over = (a - kKnee) / (1.0f - kKnee);
        const float shaped = kKnee + (1.0f - kKnee) * (over / (1.0f + over));
        return x < 0.0f ? -shaped : shaped;
    }

    int sat_hold_ = 0;
    bool limiter_enabled_ = true;
    bool sounding() const { return upper_.sounding() || lower_.sounding(); }
    // Diagnostic: how many slots are actually rendering right now.
    int voices_sounding() const {
        return upper_.voices_sounding() + lower_.voices_sounding();
    }

    // CPU governor: retire one ringing tail, taking it from whichever tone
    // is carrying more of them.
    bool shed_voice() {
        if (upper_.voices_sounding() >= lower_.voices_sounding()) {
            return upper_.shed_oldest_tail() || lower_.shed_oldest_tail();
        }
        return lower_.shed_oldest_tail() || upper_.shed_oldest_tail();
    }

    // Panel controls that apply while the patch is playing. Anything that
    // would resize a delay line or restart a voice belongs in configure().
    void set_volume(float v) { spec_.volume = v; }
    // Kept in the spec as well, so a later type change (which rebuilds the
    // reverb) does not quietly restore the patch's original balance.
    void set_reverb_balance(float b) {
        spec_.reverb.balance = b;
        reverb_.set_balance(b);
    }
    // Rebuilding empties the delay lines -- a tail in flight is lost, which
    // is what a type change on the original does too.
    void set_reverb_type(int t) {
        spec_.reverb.type = t < 0 ? 0 : (t > 31 ? 31 : t);
        reverb_.configure(spec_.reverb, sr_);
    }
    int reverb_type() const { return spec_.reverb.type; }
    // Chorus and EQ are per TONE on the real machine; the panel here edits
    // both at once and reads the upper tone back, the same simplification
    // the balance has always used.
    void set_chorus_balance(float b) {
        upper_.set_chorus_balance(b);
        lower_.set_chorus_balance(b);
    }
    void set_chorus_type(int t) {
        upper_.set_chorus_type(t);
        lower_.set_chorus_type(t);
    }
    void set_chorus_rate(float r) {
        upper_.set_chorus_rate(r);
        lower_.set_chorus_rate(r);
    }
    void set_chorus_depth(float d) {
        upper_.set_chorus_depth(d);
        lower_.set_chorus_depth(d);
    }
    void set_eq(const EqSpec& e) { upper_.set_eq(e); lower_.set_eq(e); }
    const EqSpec& eq() const { return upper_.eq(); }
    // Tone Balance, pb[33]: read straight by next_stereo each sample.
    void set_tone_balance(float b) { spec_.balance = b; }
    float tone_balance() const { return spec_.balance; }
    void set_master_cents(float c) {
        upper_.set_master_cents(c);
        lower_.set_master_cents(c);
    }
    void set_bend_semis(float st) {
        upper_.set_bend_semis(st);
        lower_.set_bend_semis(st);
    }
    void set_mod_wheel(float w) {
        upper_.set_wheel(w);
        lower_.set_wheel(w);
    }
    void set_aftertouch(float a) {
        upper_.set_aftertouch(a);
        lower_.set_aftertouch(a);
    }

    void set_note_aftertouch(int note, float a) {
        upper_.set_note_aftertouch(note, a);
        lower_.set_note_aftertouch(note, a);
    }
    void set_porta(bool sw, int time) {
        upper_.set_porta(sw, time);
        lower_.set_porta(sw, time);
    }
    // Panel "Voice Mode" (see Tone::set_same_note_reuse).
    void set_same_note_reuse(bool on) {
        upper_.set_same_note_reuse(on);
        lower_.set_same_note_reuse(on);
    }

private:
    PatchSpec spec_{};
    // Sixteen slots on the upper tone, eight on the lower: the pool is the
    // D-50's own, and only the upper tone can ever be handed all of it.
    Tone<16> upper_{};
    Tone<8> lower_{};
    Reverb reverb_{};
    float sr_ = 32000.0f;
    int solo_note_[2] = {-1, -1}; // the solo modes' held note per tone (0 upper, 1 lower)

    // The lower tone runs 128 samples (4.0 ms) behind the upper: Roland's
    // D-50 VST starts it exactly that much later on every note, key and
    // waveform tried (cross-correlation +128 at 32 kHz, corr 1.000; onsets
    // 64 against 192). Two identical tones therefore never sum coherently
    // -- a Tines or Warm Strings dual patch came out 6 dB louder here than
    // there -- and a dual patch carries a 4-ms doubling. Note-ons and
    // note-offs for the lower tone queue here, in order, and fire from the
    // sample loop.
    static constexpr uint32_t kLowerLag = 128;
    static constexpr int kPendingMax = 32;
    struct PendingLower {
        uint32_t due;
        float velocity;
        int16_t note;
        bool on;
        bool solo;
    };
    PendingLower pending_[kPendingMax];
    int pend_head_ = 0;
    int pend_count_ = 0;
    uint32_t clock_ = 0;

    void cancel_pending_lower_on(int note) {
        const int old_count = pend_count_;
        int keep = 0;
        for (int i = 0; i < old_count; ++i) {
            const PendingLower e = pending_[(pend_head_ + i) % kPendingMax];
            if (e.on && e.note == note) continue;
            pending_[(pend_head_ + keep) % kPendingMax] = e;
            ++keep;
        }
        pend_count_ = keep;
    }

    void lower_later(int note, float velocity, bool on, bool solo) {
        if (pend_count_ >= kPendingMax) { lower_now(note, velocity, on, solo); return; }
        PendingLower& e = pending_[(pend_head_ + pend_count_) % kPendingMax];
        e.due = clock_ + kLowerLag + 1;   // +1: the upper already sounds in the next sample
        e.velocity = velocity;
        e.note = static_cast<int16_t>(note);
        e.on = on;
        e.solo = solo;
        ++pend_count_;
    }
    void lower_now(int note, float velocity, bool on, bool solo) {
        if (on) {
            if (solo) solo_cut(1, note);
            lower_.note_on(note, velocity);
            if (solo) solo_note_[1] = note;
        } else {
            lower_.note_off(note);
            if (note == solo_note_[1]) solo_note_[1] = -1;
        }
    }
    void service_lower() {
        while (pend_count_ != 0 && pending_[pend_head_].due == clock_) {
            const PendingLower e = pending_[pend_head_];
            pend_head_ = (pend_head_ + 1) % kPendingMax;
            --pend_count_;
            lower_now(e.note, e.velocity, e.on, e.solo);
        }
    }

    // A solo side ends its previous note when a new one arrives.
    void solo_cut(int side, int note) {
        if (solo_note_[side] >= 0 && solo_note_[side] != note) {
            if (side == 0) upper_.note_off(solo_note_[side], true);
            else lower_.note_off(solo_note_[side], true);
        }
    }
};

}  // namespace d5
