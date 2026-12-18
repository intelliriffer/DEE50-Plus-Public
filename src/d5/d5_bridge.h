// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host-side bridge between the D-50 engine and the VST/MPC wrapper.
// The engine runs at its native 32 kHz; the wrapper owns any resampling.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "d5_engine/d5_patch.h"

class D5_Bridge {
public:
    bool init(const int16_t* pcm_blob, size_t pcm_words,
              float sample_rate = 32000.0f);

    // A raw D-50 record is exactly 448 bytes (seven 64-byte blocks).
    bool loadPatchBytes(const uint8_t* bytes, size_t len);

    // Apply a spec that was already parsed off the audio path. This still
    // configures the engine (DSP setup), but performs no file or SQL work.
    // stop_voices is for the initial load and explicit actions; an ordinary
    // patch change leaves ringing voices alone (each already latched its own
    // VoiceSpec at note-on).
    void applyPatchSpec(const d5::PatchSpec& spec, const char* name,
                        bool stop_voices = true);
    // Macro edits: replace the spec without silencing voices or clearing
    // effect tails. Existing notes finish on their old envelope; new notes
    // use the updated envelope and filter.
    void reconfigurePatchSpec(const d5::PatchSpec& spec);

    const char* patchName() const { return name_; }
    int structure() const { return spec_.upper.voice.structure; }
    float sampleRate() const { return sample_rate_; }

    void noteOn(int note, float velocity);
    void noteOff(int note);
    void allNotesOff();
    // MIDI panic / All Sound Off: kill voices and effect tails now.
    void allSoundOff();

    // CC64 hold pedal and CC66 sostenuto. Both defer key-up for the notes
    // they hold and release those notes when the pedal lifts.
    void setSustain(bool on);
    void setSostenuto(bool on);

    void setVolumePercent(int percent);
    void setReverbBalance(float balance);
    void setChorusBalance(float balance);
    void setReverbType(int type);
    int reverbType() const { return reverb_type_; }
    void setChorusType(int type);
    int chorusType() const { return chorus_type_; }
    void setChorusRate(int percent);
    int chorusRate() const { return chorus_rate_; }
    void setChorusDepth(int percent);
    int chorusDepth() const { return chorus_depth_; }
    void setToneBalance(int percent);
    int toneBalance() const { return tone_balance_; }
    // What the DSP is actually using, not just the host-side knob value.
    int appliedToneBalance() const {
        return static_cast<int>(patch_.tone_balance() * 100.0f + 0.5f);
    }
    void setModWheel(float value) { patch_.set_mod_wheel(std::clamp(value, 0.0f, 1.0f)); }
    void setPitchBendSemis(float semis);
    void setBendRange(int semis);
    int bendRangeSemis() const { return bend_range_; }
    void setChannelAftertouch(float value);
    void setNoteAftertouch(int note, float value);
    void setAftertouchAmount(float value);
    void resetAftertouch();
    // Panel "Voice Steal": on = a same-note retrigger re-voices its own
    // releasing slot instead of overlapping a new tail (see Tone).
    void setSameNoteReuse(bool on) { patch_.set_same_note_reuse(on); }

    void render(float* left, float* right, int frames);

    int activeVoices() const { return patch_.voices_sounding(); }
    bool patchSaturating() const { return patch_.saturating(); }
    void setLimiterEnabled(bool on) { patch_.setLimiterEnabled(on); }
    bool limiterEnabled() const { return patch_.limiterEnabled(); }

private:
    void readName();

    d5::Patch patch_{};
    d5::PatchSpec spec_{};
    const int16_t* blob_ = nullptr;
    size_t blob_words_ = 0;
    float sample_rate_ = 32000.0f;
    uint8_t bytes_[448] = {};
    char name_[19] = {};
    float base_volume_ = 1.0f;
    int reverb_type_ = 0;
    int chorus_type_ = 0;
    int chorus_rate_ = 35;
    int chorus_depth_ = 50;
    int tone_balance_ = 50;
    float volume_ = 1.0f;
    float reverb_balance_ = 0.5f;
    float chorus_balance_ = 0.5f;
    bool ready_ = false;
    int bend_range_ = 2;            // patch common pb[26]

    // Aftertouch: one controller sends either channel pressure or poly
    // pressure. The last source wins; at_amount_ is the global D-50 slider.
    float at_amount_ = 1.0f;
    float channel_at_ = 0.0f;
    float note_at_[128] = {};
    bool at_poly_ = false;

    // Pedal state. key_down_ is the physical key; sustained_ and sost_held_
    // are notes whose key-up is deferred by CC64 / CC66; sost_captured_ is
    // the set captured when CC66 went down.
    bool sustain_ = false;
    bool sostenuto_ = false;
    bool key_down_[128] = {};
    bool sustained_[128] = {};
    bool sost_captured_[128] = {};
    bool sost_held_[128] = {};
    void clear_pedals();
};
