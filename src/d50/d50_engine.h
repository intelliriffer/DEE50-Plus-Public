// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host-side adapter: the D-50 bridge at 32 kHz, resampled to the VST/MPC
// host rate, exposed as int16 interleaved stereo.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "d5/d5_bridge.h"
#include "d5/d5_database.h"
#include "d50_baxandall.h"

namespace d50_resampler {
constexpr int kTaps = 16;
constexpr int kHalf = 8;
constexpr int kPhases = 512;
constexpr int kRing = 1024;
constexpr int kBlock = 64;
}  // namespace d50_resampler

class D50_Engine {
public:
    bool init(const char* pcm_path, const char* db_path,
              float host_rate = 44100.0f);
    // Same engine, with PCM data decoded from the user's ROMs instead of a
    // d5_pcm.bin file. The vector must outlive the engine (it does: the
    // engine keeps it).
    bool initFromPcm(std::vector<int16_t> pcm_blob, const char* db_path,
                     float host_rate = 44100.0f);
    ~D50_Engine();

    int patchCount() const { return db_.count(); }
    bool selectPatch(int idx);
    const char* patchName() const { return name_.c_str(); }
    int patchIndex() const { return pending_apply_ ? pending_index_ : current_index_; }
    bool patchPending() const { return pending_apply_ || fade_dir_ < 0; }
    void setFadeSamples(int n) { fade_samples_ = std::clamp(n, 4, 128); }
    int fadeSamples() const { return fade_samples_; }
    bool takePatchApplied() {
        const bool applied = patch_applied_;
        patch_applied_ = false;
        return applied;
    }
    int volume() const { return volume_; }
    int activeVoices() const { return bridge_.activeVoices(); }
    D5_Database& database() { return db_; }
    const D5_Database& database() const { return db_; }
    bool ready() const { return ready_; }

    void setVolume(int percent);
    // Master output soft limiter and the patch saturator are switched
    // together. Off = raw output, clipped only at the int16 boundary.
    void setLimiterEnabled(bool on);
    bool limiterEnabled() const { return limiter_enabled_; }
    void setReverb(int percent);
    void setChorus(int percent);
    void setReverbType(int type);
    int reverbType() const;
    void setChorusType(int type);
    int chorusType() const;
    void setChorusRate(int percent);
    int chorusRate() const;
    void setChorusDepth(int percent);
    int chorusDepth() const;
    void setToneBalance(int percent);
    int toneBalance() const;
    int appliedToneBalance() const { return bridge_.appliedToneBalance(); }
    // Effective reverb/chorus values of the selected (possibly pending) patch,
    // so the host knobs can follow a patch load.
    int reverbBalance() const;
    int chorusBalance() const;

    // Master EQ, after the patch FX: clean Baxandall2 (Treble/Bass, +/-12 dB)
    // plus a clean +/-18 dB gain. Values are 0..100; 50 = 0 dB on all three.
    void setEqEnabled(bool on) { eq_enabled_ = on; eq_mix_target_ = on ? 1.0f : 0.0f; }
    bool eqEnabled() const { return eq_enabled_; }
    void setEqTreble(int pct) { eq_treble_ = std::clamp(pct, 0, 100); updateEq(); }
    void setEqBass(int pct) { eq_bass_ = std::clamp(pct, 0, 100); updateEq(); }
    void setEqOutput(int pct) { eq_output_ = std::clamp(pct, 0, 100); updateEq(); }
    int eqTreble() const { return eq_treble_; }
    int eqBass() const { return eq_bass_; }
    int eqOutput() const { return eq_output_; }

    // Clip indicator: true for ~150 ms after the pre-saturator signal went
    // over full scale; clipRevision() bumps on each new event.
    bool clipActive() const { return clip_hold_ > 0; }
    uint32_t clipRevision() const { return clip_rev_.load(std::memory_order_relaxed); }

    enum Macro {
        kMacAttack = 0, kMacDecay, kMacSustain, kMacRelease,
        kMacCutoff, kMacFilterEg, kMacResonance, kMacCount
    };
    void setMacro(int macro, int percent);
    void resetMacros();
    int macro(int which) const;
    void setResetLoad(bool on);
    bool resetLoad() const { return reset_load_; }
    void setFxEnabled(bool on);
    bool fxEnabled() const { return fx_enabled_; }
    // Panel "Voice Steal": off = authentic overlapping release tails; on =
    // a same-note retrigger re-voices its own releasing slot.
    void setSameNoteReuse(bool on) { bridge_.setSameNoteReuse(on); }

    void noteOn(int note, int velocity);
    void noteOff(int note);
    void allNotesOff();
    void allSoundOff();
    void setSustain(bool on) { bridge_.setSustain(on); }     // CC64
    void setSostenuto(bool on) { bridge_.setSostenuto(on); } // CC66
    void setModWheel(int value);   // 0..127
    int modWheel() const { return mod_wheel_; }
    void setPitchBendSemis(float semis);
    int bendRangeSemis() const { return bridge_.bendRangeSemis(); }
    void setChannelAftertouch(float value);
    void setNoteAftertouch(int note, float value);
    void setAftertouchAmount(float value);
    void resetAftertouch() { bridge_.resetAftertouch(); }
    bool selectBankProgram(int msb, int lsb, int pc);
    // Exact project state: restore the saved patch bytes independently of
    // the current database row, and keep the saved display name.
    bool loadRawPatch(const uint8_t* raw, const char* name, int idx);
    const std::array<uint8_t, 448>& rawPatch() const { return current_raw_; }

    // Host-rate interleaved stereo int16, `frames` frames (2 shorts each).
    void render(int16_t* out, int frames);

private:
    bool initCommon(const char* db_path, float host_rate);
    void renderEngineBlock();
    void writeRing();
    void applyPending(bool stop_voices);

    D5_Bridge bridge_{};
    D5_Database db_{};
    std::string name_{};
    std::string pcm_path_{};
    std::vector<int16_t> pcm_blob_{};
    d5::PatchSpec pending_spec_{};
    std::array<uint8_t, 448> current_raw_{};
    std::string pending_name_{};
    int pending_index_ = 0;
    int current_index_ = 0;
    bool pending_apply_ = false;
    bool patch_applied_ = false;
    bool started_ = false;
    float fade_gain_ = 1.0f;
    int fade_dir_ = 0;
    int fade_samples_ = 12;
    float in_l_[d50_resampler::kRing] = {};
    float in_r_[d50_resampler::kRing] = {};
    float blk_l_[d50_resampler::kBlock] = {};
    float blk_r_[d50_resampler::kBlock] = {};
    long long have_ = 0;
    // 32.32 fixed-point resampler phase: the high word is the engine-sample
    // index and the low word the fraction. This is one integer add and a
    // shift per output sample -- no double math and no std::floor, both of
    // which are slow on a 32-bit Cortex-A17.
    uint64_t phase_ = static_cast<uint64_t>(d50_resampler::kHalf) << 32;
    uint64_t step_fp_ = 0;   // 32000 / host_rate in 32.32, set in init()
    int volume_ = 100;
    bool limiter_enabled_ = true;
    int reverb_ = 100;
    int chorus_ = 100;
    int macros_[kMacCount] = {};
    bool reset_load_ = false;
    bool fx_enabled_ = true;
    d50_eq::BaxandallEq eq_{};
    bool eq_enabled_ = false;
    float eq_mix_ = 0.0f;          // dry/wet ramp for click-free On/Off
    float eq_mix_target_ = 0.0f;
    float eq_mix_alpha_ = 0.004f;
    int clip_hold_ = 0;
    int clip_hold_samples_ = 0;
    std::atomic<uint32_t> clip_rev_{0};
    int eq_treble_ = 50;
    int eq_bass_ = 50;
    int eq_output_ = 50;
    float eq_gain_target_ = 1.0f;
    float eq_gain_cur_ = 1.0f;
    float eq_gain_alpha_ = 0.002f;
    void updateEq();
    int mod_wheel_ = 0;
    bool ready_ = false;
    bool assets_acquired_ = false;

    void applyFxBalances();
    void applyModWheel();
    d5::PatchSpec makeSpec(const uint8_t* raw) const;
};
