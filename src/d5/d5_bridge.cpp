// SPDX-License-Identifier: GPL-3.0-or-later

#include "d5/d5_bridge.h"

#include <algorithm>
#include <cstring>

#include "d5_engine/d5_patch_map.h"
#include "d5_pcm_table.h"

bool D5_Bridge::init(const int16_t* pcm_blob, size_t pcm_words,
                     float sample_rate) {
    if (!pcm_blob || pcm_words < d5::kPcmWords) return false;
    blob_ = pcm_blob;
    blob_words_ = pcm_words;
    sample_rate_ = sample_rate > 0.0f ? sample_rate : 32000.0f;
    ready_ = false;
    name_[0] = 0;
    return true;
}

void D5_Bridge::readName() {
    static const char kChars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                 "abcdefghijklmnopqrstuvwxyz1234567890-";
    int end = 0;
    for (int k = 0; k < 18; ++k) {
        const int v = bytes_[6 * 64 + k] & 0x3F;
        name_[k] = (v < static_cast<int>(sizeof(kChars) - 1)) ? kChars[v] : ' ';
        if (name_[k] != ' ') end = k + 1;
    }
    name_[end] = 0;
}

bool D5_Bridge::loadPatchBytes(const uint8_t* bytes, size_t len) {
    if (!blob_ || !bytes || len != 448) return false;

    std::memcpy(bytes_, bytes, 448);
    const d5::PatchSpec spec = d5::patch_from_bytes(bytes_, blob_);
    readName();
    applyPatchSpec(spec, name_);
    return true;
}

void D5_Bridge::reconfigurePatchSpec(const d5::PatchSpec& spec) {
    spec_ = spec;
    bend_range_ = spec_.bend_range;
    patch_.reconfigure(spec_);
    // A macro edit rebuilds the spec from the stored patch. Put the live
    // panel controls back afterwards or the rebuild silently restores the
    // patch's tone balance, volume and effect balances.
    patch_.set_volume(volume_);
    patch_.set_tone_balance(tone_balance_ * 0.01f);
    patch_.set_reverb_balance(reverb_balance_);
    patch_.set_chorus_balance(chorus_balance_);
}

void D5_Bridge::applyPatchSpec(const d5::PatchSpec& spec, const char* name,
                               bool stop_voices) {
    if (stop_voices) allNotesOff();
    spec_ = spec;
    bend_range_ = spec_.bend_range;
    base_volume_ = spec_.volume;
    reverb_type_ = spec_.reverb.type;
    chorus_type_ = spec_.upper.chorus.type;
    chorus_rate_ = static_cast<int>(spec_.upper.chorus.rate * 100.0f + 0.5f);
    chorus_depth_ = static_cast<int>(spec_.upper.chorus.depth * 100.0f + 0.5f);
    tone_balance_ = static_cast<int>(spec_.balance * 100.0f + 0.5f);
    volume_ = spec_.volume;
    reverb_balance_ = spec_.reverb.balance;
    chorus_balance_ = spec_.upper.chorus.balance;
    // configure() already cleared the EQ, chorus and reverb. A normal
    // program change must leave active voices alone: each voice latched its
    // own VoiceSpec at note-on, like the hardware's per-voice registers.
    patch_.configure(spec_, sample_rate_);
    if (stop_voices) patch_.reset_voices();
    if (name) {
        std::strncpy(name_, name, 18);
        name_[18] = 0;
    }
    ready_ = true;
}


void D5_Bridge::noteOn(int note, float velocity) {
    if (!ready_) return;
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    key_down_[note] = true;
    patch_.note_on(note, std::clamp(velocity, 0.0f, 1.0f));
    const float at = (at_poly_ ? note_at_[note] : channel_at_) * at_amount_;
    patch_.set_note_aftertouch(note, at);
}

void D5_Bridge::setPitchBendSemis(float semis) {
    patch_.set_bend_semis(semis);
}

void D5_Bridge::setBendRange(int semis) {
    bend_range_ = semis < 0 ? 0 : (semis > 12 ? 12 : semis);
}

void D5_Bridge::setChannelAftertouch(float value) {
    if (!ready_) return;
    channel_at_ = std::clamp(value, 0.0f, 1.0f);
    at_poly_ = false;
    patch_.set_aftertouch(channel_at_ * at_amount_);
}

void D5_Bridge::setNoteAftertouch(int note, float value) {
    if (!ready_ || note < 0 || note > 127) return;
    // A poly controller is a different source from channel pressure. On its
    // first message, drop the channel value so the global amount cannot
    // leave some voices on the old source.
    if (!at_poly_) patch_.set_aftertouch(0.0f);
    note_at_[note] = std::clamp(value, 0.0f, 1.0f);
    at_poly_ = true;
    patch_.set_note_aftertouch(note, note_at_[note] * at_amount_);
}

void D5_Bridge::setAftertouchAmount(float value) {
    // Sensitivity is not a live pressure source. Changing it must not
    // retroactively modulate a held note or let a stale channel/poly value
    // reach the next note. Only a fresh 0xD0/0xA0 message applies it.
    at_amount_ = std::clamp(value, 0.0f, 1.0f);
    resetAftertouch();
}

void D5_Bridge::resetAftertouch() {
    channel_at_ = 0.0f;
    for (float& a : note_at_) a = 0.0f;
    at_poly_ = false;
}

void D5_Bridge::noteOff(int note) {
    if (!ready_) return;
    if (note < 0 || note > 127) return;
    key_down_[note] = false;
    bool defer = false;
    if (sustain_) { sustained_[note] = true; defer = true; }
    if (sostenuto_ && sost_captured_[note]) { sost_held_[note] = true; defer = true; }
    if (!defer) patch_.note_off(note);
}

void D5_Bridge::setSustain(bool on) {
    if (!ready_ || sustain_ == on) return;
    sustain_ = on;
    if (on) return;
    // Pedal up: let go of every note whose key-up was deferred, unless the
    // key is down again or the sostenuto pedal is still holding it.
    for (int n = 0; n < 128; ++n) {
        if (!sustained_[n]) continue;
        sustained_[n] = false;
        if (!key_down_[n] && !sost_held_[n]) patch_.note_off(n);
    }
}

void D5_Bridge::setSostenuto(bool on) {
    if (!ready_ || sostenuto_ == on) return;
    sostenuto_ = on;
    if (on) {
        // Capture only the keys physically held at the moment the pedal goes
        // down; later notes are not caught by the sostenuto.
        for (int n = 0; n < 128; ++n) if (key_down_[n]) sost_captured_[n] = true;
        return;
    }
    for (int n = 0; n < 128; ++n) {
        if (!sost_captured_[n]) continue;
        sost_captured_[n] = false;
        if (!sost_held_[n]) continue;
        sost_held_[n] = false;
        if (!key_down_[n] && !sustained_[n]) patch_.note_off(n);
    }
}

void D5_Bridge::clear_pedals() {
    sustain_ = false;
    sostenuto_ = false;
    for (int n = 0; n < 128; ++n) {
        key_down_[n] = false;
        sustained_[n] = false;
        sost_captured_[n] = false;
        sost_held_[n] = false;
    }
}

void D5_Bridge::allNotesOff() {
    clear_pedals();
    for (int n = 0; n < 128; ++n) patch_.note_off(n);
}

void D5_Bridge::allSoundOff() {
    clear_pedals();
    resetAftertouch();
    patch_.silence();
}

void D5_Bridge::setVolumePercent(int percent) {
    if (!ready_) return;
    volume_ = static_cast<float>(std::clamp(percent, 0, 100)) * 0.01f;
    patch_.set_volume(volume_);
}

void D5_Bridge::setReverbBalance(float balance) {
    if (!ready_) return;
    reverb_balance_ = std::clamp(balance, 0.0f, 1.0f);
    patch_.set_reverb_balance(reverb_balance_);
}

void D5_Bridge::setChorusBalance(float balance) {
    if (!ready_) return;
    chorus_balance_ = std::clamp(balance, 0.0f, 1.0f);
    patch_.set_chorus_balance(chorus_balance_);
}

void D5_Bridge::setReverbType(int type) {
    if (!ready_) return;
    reverb_type_ = std::clamp(type, 0, 31);
    patch_.set_reverb_type(reverb_type_);
}

void D5_Bridge::setChorusType(int type) {
    if (!ready_) return;
    chorus_type_ = std::clamp(type, 0, 7);
    patch_.set_chorus_type(chorus_type_);
}

void D5_Bridge::setChorusRate(int percent) {
    if (!ready_) return;
    chorus_rate_ = std::clamp(percent, 0, 100);
    patch_.set_chorus_rate(static_cast<float>(chorus_rate_) * 0.01f);
}

void D5_Bridge::setChorusDepth(int percent) {
    if (!ready_) return;
    chorus_depth_ = std::clamp(percent, 0, 100);
    patch_.set_chorus_depth(static_cast<float>(chorus_depth_) * 0.01f);
}

void D5_Bridge::setToneBalance(int percent) {
    if (!ready_) return;
    tone_balance_ = std::clamp(percent, 0, 100);
    patch_.set_tone_balance(static_cast<float>(tone_balance_) * 0.01f);
}

void D5_Bridge::render(float* left, float* right, int frames) {
    if (!left || !right || frames <= 0) return;
    if (!ready_) {
        std::fill(left, left + frames, 0.0f);
        std::fill(right, right + frames, 0.0f);
        return;
    }
    for (int i = 0; i < frames; ++i) {
        // Patch::next_stereo already applies its saturator, so the output is
        // inside +/-1; clamping it again was two compares per side per sample.
        patch_.next_stereo(left[i], right[i]);
    }
}
