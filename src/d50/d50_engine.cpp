// SPDX-License-Identifier: GPL-3.0-or-later

#include "d50/d50_engine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#if defined(__linux__)
#include <malloc.h>
#endif

#include "d5_engine/d5_patch_map.h"

using namespace d50_resampler;

namespace {

constexpr double kPi = 3.14159265358979323846;

float g_tab[kPhases + 1][kTaps];
bool g_tab_ready = false;

double bessel_i0(double x) {
    double s = 1.0;
    double t = 1.0;
    for (int k = 1; k < 30; ++k) {
        t *= (x / (2.0 * k)) * (x / (2.0 * k));
        s += t;
    }
    return s;
}

void build_table() {
    if (g_tab_ready) return;
    const double fc = 0.47;
    const double beta = 7.5;
    const double i0b = bessel_i0(beta);
    for (int p = 0; p <= kPhases; ++p) {
        const double frac = static_cast<double>(p) / kPhases;
        double sum = 0.0;
        double h[kTaps];
        for (int j = 0; j < kTaps; ++j) {
            const double d = frac + (kHalf - 1) - j;
            const double x = 2.0 * fc * d;
            const double sinc = std::fabs(x) < 1e-9
                                    ? 1.0
                                    : std::sin(kPi * x) / (kPi * x);
            const double r = d / kHalf;
            const double w = std::fabs(r) >= 1.0
                                 ? 0.0
                                 : bessel_i0(beta * std::sqrt(1.0 - r * r)) / i0b;
            h[j] = 2.0 * fc * sinc * w;
            sum += h[j];
        }
        for (int j = 0; j < kTaps; ++j) g_tab[p][j] = static_cast<float>(h[j] / sum);
    }
    g_tab_ready = true;
}

float soft(float x) {
    constexpr float kKnee = 0.89125f; // -1 dBFS
    constexpr float kRange = 1.0f - kKnee;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float over = (a - kKnee) / kRange;
    const float y = kKnee + kRange * (over / (1.0f + over));
    return x < 0.0f ? -y : y;
}

// Flush denormal results to zero on the audio thread. The reverb and chorus
// feedback loops decay into denormals and would otherwise keep paying the
// slow path forever; below -140 dBFS this is inaudible. Per-thread (FPCR /
// FPSCR), so it is applied once on the thread that renders.
void enable_flush_to_zero() {
#if defined(__aarch64__)
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (uint64_t(1) << 24);   // FZ
    __asm__ __volatile__("msr fpcr, %0" :: "r"(fpcr));
#elif defined(__arm__)
    uint32_t fpscr;
    __asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr));
    fpscr |= (1u << 24);           // FZ
    __asm__ __volatile__("vmsr fpscr, %0" :: "r"(fpscr));
#endif
}

uint8_t offset_panel(uint8_t v, int pct) {
    // Bipolar offsets are in panel points, not multipliers: attack 0 +50
    // must still open the envelope, and -50 at 100 must still shorten it.
    int r = static_cast<int>(v) + pct;
    if (r < 0) r = 0;
    if (r > 100) r = 100;
    return static_cast<uint8_t>(r);
}

void apply_macros_to_patch(uint8_t* raw, const int* macro) {
    // The four partial blocks (upper P1/P2, lower P1/P2). The two common
    // blocks and the patch block are not envelopes or partial filters.
    static const int blocks[4] = {0, 1, 3, 4};
    for (int b : blocks) {
        uint8_t* p = raw + b * 64;
        p[39] = offset_panel(p[39], macro[D50_Engine::kMacAttack]);
        p[40] = offset_panel(p[40], macro[D50_Engine::kMacDecay]);
        p[41] = offset_panel(p[41], macro[D50_Engine::kMacDecay]);
        p[42] = offset_panel(p[42], macro[D50_Engine::kMacDecay]);
        p[43] = offset_panel(p[43], macro[D50_Engine::kMacRelease]);
        p[47] = offset_panel(p[47], macro[D50_Engine::kMacSustain]);
        p[13] = offset_panel(p[13], macro[D50_Engine::kMacCutoff]);
        p[18] = offset_panel(p[18], macro[D50_Engine::kMacFilterEg]);
        // Resonance is panel 0..30, so map the same -50..+50 knob across
        // that smaller range instead of letting it saturate immediately.
        int res = static_cast<int>(p[14]) + macro[D50_Engine::kMacResonance] * 30 / 50;
        if (res < 0) res = 0;
        if (res > 30) res = 30;
        p[14] = static_cast<uint8_t>(res);
    }
}

std::vector<int16_t> read_pcm(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return {};
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 0 || (n & 1)) {
        std::fclose(f);
        return {};
    }
    std::vector<int16_t> out(static_cast<size_t>(n) / 2);
    const size_t got = std::fread(out.data(), 1, static_cast<size_t>(n), f);
    std::fclose(f);
    if (got != static_cast<size_t>(n)) return {};
    return out;
}


std::mutex g_blob_mu;
std::vector<int16_t> g_blob;
std::string g_blob_path;

const std::vector<int16_t>& shared_pcm(const char* path) {
    std::lock_guard<std::mutex> lk(g_blob_mu);
    if (g_blob.empty() || g_blob_path != path) {
        g_blob = read_pcm(path);
        g_blob_path = path;
    }
    return g_blob;
}

void clear_pcm_cache() {
    std::lock_guard<std::mutex> lk(g_blob_mu);
    g_blob.clear();
    g_blob.shrink_to_fit();
    g_blob_path.clear();
}

std::mutex g_assets_mu;
int g_assets_refs = 0;

void assets_acquire() {
    std::lock_guard<std::mutex> lk(g_assets_mu);
    ++g_assets_refs;
}

void assets_release() {
    bool last = false;
    {
        std::lock_guard<std::mutex> lk(g_assets_mu);
        if (g_assets_refs > 0) --g_assets_refs;
        last = g_assets_refs == 0;
    }
    if (last) {
        clear_pcm_cache();
        D5_Database::clearCache();
#if defined(__linux__)
        malloc_trim(0);
#endif
    }
}

}  // namespace

bool D50_Engine::init(const char* pcm_path, const char* db_path,
                      float host_rate) {
    ready_ = false;
    if (!assets_acquired_) { assets_acquire(); assets_acquired_ = true; }
    if (!pcm_path || !db_path || host_rate < 8000.0f || host_rate > 192000.0f) {
        return false;
    }

    pcm_path_ = pcm_path;
    pcm_blob_.clear();
    const std::vector<int16_t>& blob = shared_pcm(pcm_path);
    if (blob.empty()) return false;
    if (!bridge_.init(blob.data(), blob.size(), 32000.0f)) return false;
    return initCommon(db_path, host_rate);
}

bool D50_Engine::initFromPcm(std::vector<int16_t> pcm_blob, const char* db_path,
                             float host_rate) {
    ready_ = false;
    if (!assets_acquired_) { assets_acquire(); assets_acquired_ = true; }
    if (pcm_blob.empty() || !db_path ||
        host_rate < 8000.0f || host_rate > 192000.0f) {
        return false;
    }
    pcm_path_.clear();
    pcm_blob_ = std::move(pcm_blob);
    if (!bridge_.init(pcm_blob_.data(), pcm_blob_.size(), 32000.0f)) return false;
    return initCommon(db_path, host_rate);
}

bool D50_Engine::initCommon(const char* db_path, float host_rate) {
    if (!db_.open(db_path)) return false;
    if (!db_.loadAll()) return false;
    db_.close();   // all queries now read entries_; no SQLite below.

    // 32000 / host_rate as a 32.32 fixed-point step. The rounded step is off
    // by less than half a 2^-32 sample, so the resampler phase cannot drift
    // audibly even over hours of playback.
    step_fp_ = static_cast<uint64_t>(
        (32000.0 / static_cast<double>(host_rate)) * 4294967296.0 + 0.5);
    have_ = 0;
    phase_ = static_cast<uint64_t>(kHalf) << 32;
    std::fill(in_l_, in_l_ + kRing, 0.0f);
    std::fill(in_r_, in_r_ + kRing, 0.0f);
    build_table();
    eq_.set_sample_rate(static_cast<double>(host_rate));
    eq_gain_alpha_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.010 * static_cast<double>(host_rate))));
    eq_mix_alpha_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.005 * static_cast<double>(host_rate))));
    clip_hold_samples_ = static_cast<int>(0.150 * static_cast<double>(host_rate));
    updateEq();

    bridge_.setLimiterEnabled(limiter_enabled_);
    ready_ = true;
    if (!selectPatch(1)) {
        ready_ = false;
        return false;
    }
    return true;
}

D50_Engine::~D50_Engine() {
    if (assets_acquired_) {
        assets_acquired_ = false;
        assets_release();
    }
}

bool D50_Engine::selectPatch(int idx) {
    const D5_Database::Entry* entry = db_.find(idx);
    if (!entry) return false;
    current_raw_ = entry->bytes;
    if (reset_load_) {
        for (int& m : macros_) m = 0;
    }
    pending_spec_ = makeSpec(current_raw_.data());
    pending_name_ = entry->name;
    pending_index_ = idx;
    pending_apply_ = true;
    name_ = pending_name_;
    volume_ = std::clamp(static_cast<int>(pending_spec_.volume * 100.0f + 0.5f), 0, 100);
    if (!started_) {
        applyPending(true);
    } else {
        fade_dir_ = -1;   // fade out; render() applies at zero gain
    }
    return true;
}

d5::PatchSpec D50_Engine::makeSpec(const uint8_t* raw) const {
    std::array<uint8_t, 448> work{};
    std::memcpy(work.data(), raw, work.size());
    apply_macros_to_patch(work.data(), macros_);
    const int16_t* pcm = pcm_blob_.empty()
                           ? shared_pcm(pcm_path_.c_str()).data()
                           : pcm_blob_.data();
    d5::PatchSpec spec = d5::patch_from_bytes(work.data(), pcm);
    // Aftertouch must not bend pitch on Force/Roli-style controllers.
    spec.upper.voice.at_bend_semis = 0.0f;
    spec.lower.voice.at_bend_semis = 0.0f;
    return spec;
}

void D50_Engine::setMacro(int macro, int percent) {
    if (macro < 0 || macro >= kMacCount) return;
    const int v = std::clamp(percent, -50, 50);
    // The host can resend the same value every knob tick; rebuilding the
    // whole patch spec (and re-tuning the EQ) for an unchanged macro is
    // wasted work under the audio lock.
    if (macros_[macro] == v) return;
    macros_[macro] = v;
    if (current_index_ > 0) {
        const d5::PatchSpec spec = makeSpec(current_raw_.data());
        bridge_.reconfigurePatchSpec(spec);
    }
}

void D50_Engine::resetMacros() {
    bool any = false;
    for (int& m : macros_) { if (m != 0) { m = 0; any = true; } }
    if (!any) return;
    if (current_index_ > 0) {
        const d5::PatchSpec spec = makeSpec(current_raw_.data());
        bridge_.reconfigurePatchSpec(spec);
    }
}

int D50_Engine::macro(int which) const {
    if (which < 0 || which >= kMacCount) return 0;
    return macros_[which];
}

void D50_Engine::setResetLoad(bool on) { reset_load_ = on; }

void D50_Engine::setFxEnabled(bool on) {
    fx_enabled_ = on;
    applyFxBalances();
}

void D50_Engine::applyFxBalances() {
    bridge_.setReverbBalance(fx_enabled_ ? static_cast<float>(reverb_) * 0.01f : 0.0f);
    bridge_.setChorusBalance(fx_enabled_ ? static_cast<float>(chorus_) * 0.01f : 0.0f);
}

void D50_Engine::applyPending(bool stop_voices) {
    if (!pending_apply_) return;
    bridge_.applyPatchSpec(pending_spec_, pending_name_.c_str(), stop_voices);
    // The patch carries its own reverb/chorus balances; the panel controls
    // follow the patch on load. Do not overwrite them with the adapter's
    // defaults -- that muted the dry path and left only the wet chorus.
    reverb_ = static_cast<int>(pending_spec_.reverb.balance * 100.0f + 0.5f);
    chorus_ = static_cast<int>(pending_spec_.upper.chorus.balance * 100.0f + 0.5f);
    bridge_.setVolumePercent(volume_);
    applyFxBalances();
    applyModWheel();
    current_index_ = pending_index_;
    pending_apply_ = false;
    patch_applied_ = true;
}


void D50_Engine::setVolume(int percent) {
    volume_ = std::clamp(percent, 0, 100);
    bridge_.setVolumePercent(volume_);
}

void D50_Engine::setLimiterEnabled(bool on) {
    limiter_enabled_ = on;
    bridge_.setLimiterEnabled(on);
    clip_hold_ = 0;   // the LED must reflect the new mode immediately
}

void D50_Engine::setReverb(int percent) {
    reverb_ = std::clamp(percent, 0, 100);
    applyFxBalances();
}

void D50_Engine::setChorus(int percent) {
    chorus_ = std::clamp(percent, 0, 100);
    applyFxBalances();
}

void D50_Engine::setReverbType(int type) { bridge_.setReverbType(type); }
int D50_Engine::reverbBalance() const {
    return pending_apply_ ? static_cast<int>(pending_spec_.reverb.balance * 100.0f + 0.5f)
                          : reverb_;
}
int D50_Engine::chorusBalance() const {
    return pending_apply_ ? static_cast<int>(pending_spec_.upper.chorus.balance * 100.0f + 0.5f)
                          : chorus_;
}
int D50_Engine::reverbType() const {
    return pending_apply_ ? pending_spec_.reverb.type : bridge_.reverbType();
}
void D50_Engine::setChorusType(int type) { bridge_.setChorusType(type); }
int D50_Engine::chorusType() const {
    return pending_apply_ ? pending_spec_.upper.chorus.type : bridge_.chorusType();
}
void D50_Engine::setChorusRate(int percent) { bridge_.setChorusRate(percent); }
int D50_Engine::chorusRate() const {
    return pending_apply_
               ? static_cast<int>(pending_spec_.upper.chorus.rate * 100.0f + 0.5f)
               : bridge_.chorusRate();
}
void D50_Engine::setChorusDepth(int percent) { bridge_.setChorusDepth(percent); }
int D50_Engine::chorusDepth() const {
    return pending_apply_
               ? static_cast<int>(pending_spec_.upper.chorus.depth * 100.0f + 0.5f)
               : bridge_.chorusDepth();
}
void D50_Engine::setToneBalance(int percent) { bridge_.setToneBalance(percent); }
int D50_Engine::toneBalance() const {
    return pending_apply_
               ? static_cast<int>(pending_spec_.balance * 100.0f + 0.5f)
               : bridge_.toneBalance();
}

void D50_Engine::updateEq() {
    eq_.set_params(static_cast<float>(eq_treble_) * 0.01f,
                   static_cast<float>(eq_bass_) * 0.01f);
    // Gain: 0..100 -> -18..+18 dB (50 = 0 dB).
    eq_gain_target_ = static_cast<float>(
        std::pow(10.0, (static_cast<int>(eq_output_) - 50) * 0.36 / 20.0));
}

void D50_Engine::setModWheel(int value) {
    mod_wheel_ = std::clamp(value, 0, 127);
    applyModWheel();
}

void D50_Engine::setPitchBendSemis(float semis) {
    bridge_.setPitchBendSemis(semis);
}

void D50_Engine::setChannelAftertouch(float value) {
    bridge_.setChannelAftertouch(value);
}

void D50_Engine::setNoteAftertouch(int note, float value) {
    bridge_.setNoteAftertouch(note, value);
}

void D50_Engine::setAftertouchAmount(float value) {
    bridge_.setAftertouchAmount(value);
}

void D50_Engine::applyModWheel() {
    bridge_.setModWheel(static_cast<float>(mod_wheel_) / 127.0f);
}

bool D50_Engine::selectBankProgram(int msb, int lsb, int pc) {
    const int idx = db_.findBankProgram(msb & 0x7f, lsb & 0x7f, pc & 0x7f);
    if (idx <= 0) return false;
    return selectPatch(idx);
}

bool D50_Engine::loadRawPatch(const uint8_t* raw, const char* name, int idx) {
    if (!raw) return false;
    std::memcpy(current_raw_.data(), raw, current_raw_.size());
    pending_spec_ = makeSpec(current_raw_.data());
    pending_name_ = name ? name : "";
    pending_index_ = idx > 0 ? idx : 0;
    pending_apply_ = true;
    name_ = pending_name_;
    if (!started_) applyPending(true);
    else fade_dir_ = -1;
    return true;
}

void D50_Engine::noteOn(int note, int velocity) {
    bridge_.noteOn(note, std::clamp(velocity, 0, 127) / 127.0f);
}

void D50_Engine::noteOff(int note) { bridge_.noteOff(note); }

void D50_Engine::allNotesOff() { bridge_.allNotesOff(); }
void D50_Engine::allSoundOff() { bridge_.allSoundOff(); }

void D50_Engine::renderEngineBlock() {
    bridge_.render(blk_l_, blk_r_, kBlock);
}

void D50_Engine::writeRing() {
    for (int j = 0; j < kBlock; ++j) {
        const int w = static_cast<int>((have_ + j) & (kRing - 1));
        in_l_[w] = blk_l_[j];
        in_r_[w] = blk_r_[j];
    }
    have_ += kBlock;
}

void D50_Engine::render(int16_t* out, int frames) {
    if (!out || frames <= 0) return;
    if (!ready_) {
        std::memset(out, 0, sizeof(int16_t) * 2 * static_cast<size_t>(frames));
        return;
    }

    started_ = true;
    static thread_local bool ftz_ready = false;
    if (!ftz_ready) {
        enable_flush_to_zero();
        ftz_ready = true;
    }
    // Level calibration against Roland's VST3 on six factory patches
    // (44.1 kHz, note 60, velocity 100): our raw engine is a median 8.6 dB
    // below it. This is the master gain that brings RMS into line while
    // leaving peak headroom for the saturator.
#ifndef D50_OUTPUT_GAIN
#define D50_OUTPUT_GAIN 2.70f
#endif
    // Patch volume is applied inside Patch (and drives this knob); the
    // master stage applies the calibrated output gain only, once.
    const float gain = D50_OUTPUT_GAIN;
    const float fade_step = 1.0f / static_cast<float>(fade_samples_);
    for (int f = 0; f < frames; ++f) {
        if (fade_dir_ != 0) {
            fade_gain_ += static_cast<float>(fade_dir_) * fade_step;
            if (fade_gain_ <= 0.0f) {
                fade_gain_ = 0.0f;
                if (pending_apply_) {
                    applyPending(false);
                    fade_dir_ = 1;
                } else {
                    fade_dir_ = 0;
                }
            } else if (fade_gain_ >= 1.0f) {
                fade_gain_ = 1.0f;
                fade_dir_ = 0;
            }
        }
        const uint64_t n0 = phase_ >> 32;
        while (n0 + kHalf >= static_cast<uint64_t>(have_)) {
            renderEngineBlock();
            writeRing();
        }
        float pf = static_cast<float>(phase_ & 0xFFFFFFFFu) *
                   (static_cast<float>(kPhases) / 4294967296.0f);
        int p = static_cast<int>(pf);
        float t = pf - static_cast<float>(p);
        if (p >= kPhases) { p = kPhases - 1; t = 1.0f; }
        float l = 0.0f;
        float r = 0.0f;
        for (int j = 0; j < kTaps; ++j) {
            const float h =
                g_tab[p][j] + t * (g_tab[p + 1][j] - g_tab[p][j]);
            const int w = static_cast<int>(
                (n0 - (kHalf - 1) + static_cast<uint64_t>(j)) &
                static_cast<uint64_t>(kRing - 1));
            l += h * in_l_[w];
            r += h * in_r_[w];
        }
        phase_ += step_fp_;
        // Master EQ / output trim: after the patch's own FX and the resampler,
        // before the calibrated master gain and the soft saturator.
        // EQ with a short dry/wet ramp so On/Off does not click.
        if (eq_mix_ != eq_mix_target_ || eq_mix_ > 0.0f) {
            eq_mix_ += (eq_mix_target_ - eq_mix_) * eq_mix_alpha_;
            if (std::fabs(eq_mix_target_ - eq_mix_) < 1e-4f)
                eq_mix_ = eq_mix_target_;
            if (eq_mix_ > 0.0f) {
                float wl = l, wr = r;
                eq_.process(wl, wr);
                l += (wl - l) * eq_mix_;
                r += (wr - r) * eq_mix_;
            }
        }
        // Smooth the output gain per sample so the Gain knob does not zipper.
        if (eq_gain_cur_ != eq_gain_target_) {
            eq_gain_cur_ += (eq_gain_target_ - eq_gain_cur_) * eq_gain_alpha_;
            if (std::fabs(eq_gain_target_ - eq_gain_cur_) < 1e-4f)
                eq_gain_cur_ = eq_gain_target_;
        }
        l *= eq_gain_cur_;
        r *= eq_gain_cur_;
        const float g = gain * fade_gain_;
        const float ol = l * g;
        const float orr = r * g;
        // Limiter on: soft-limit at -1 dBFS and light the LED when either
        // the patch saturator or the master limiter is active.
        // Limiter off: bypass both and hard-clamp only at the int16 boundary;
        // the LED then means a real 0 dBFS output over.
        float sl, sr;
        bool over;
        if (limiter_enabled_) {
            sl = soft(ol);
            sr = soft(orr);
            over = std::fabs(ol) > 0.89125f || std::fabs(orr) > 0.89125f ||
                   bridge_.patchSaturating();
        } else {
            sl = std::clamp(ol, -1.0f, 1.0f);
            sr = std::clamp(orr, -1.0f, 1.0f);
            over = std::fabs(ol) >= 1.0f || std::fabs(orr) >= 1.0f;
        }
        if (over) {
            if (clip_hold_ <= 0) clip_rev_.fetch_add(1, std::memory_order_relaxed);
            clip_hold_ = clip_hold_samples_;
        } else if (clip_hold_ > 0) {
            --clip_hold_;
        }
        out[2 * f] = static_cast<int16_t>(std::lrintf(sl * 32767.0f));
        out[2 * f + 1] = static_cast<int16_t>(std::lrintf(sr * 32767.0f));
    }
}
