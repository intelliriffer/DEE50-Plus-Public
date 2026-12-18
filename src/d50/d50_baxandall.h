// SPDX-License-Identifier: MIT
//
// Airwindows Baxandall2 (clean, no Console5), retuned for the D-50+ master bus.
// Original: Copyright (c) 2016 airwindows, MIT license.
//
// The original Baxandall2 is +/-24 dB; here the same topology/curve is scaled
// to +/-12 dB so it behaves as a master tone control. Interleaved A/B biquads
// are kept verbatim (treble = input - lowpass at 4410*gain, bass = lowpass at
// 8820/gain, Q 0.4 / 0.2). 0.5 on each control is 0 dB. No sin/asin, no dither:
// this is the clean, cheapest path.
#pragma once

#include <cmath>

namespace d50_eq {

class BaxandallEq {
public:
    BaxandallEq() { recompute(); }

    void set_sample_rate(double sr) {
        sr_ = sr > 1000.0 ? sr : 44100.0;
        alpha_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.020 * sr_)));
        recompute();
    }

    // treble/bass in 0..1; 0.5 = 0 dB, range +/-12 dB.
    // Targets only; the coefficients are moved there smoothly in process()
    // so a knob drag does not jump the filter (zipper noise).
    void set_params(float treble, float bass) {
        target_a_ = clamp01(treble);
        target_b_ = clamp01(bass);
    }

    void process(float& out_l, float& out_r) {
        // One-pole parameter smoothing, with the coefficients recomputed at
        // a control interval (16 samples) while a knob is moving.
        cur_a_ += (target_a_ - cur_a_) * alpha_;
        cur_b_ += (target_b_ - cur_b_) * alpha_;
        if (std::fabs(target_a_ - cur_a_) < 1e-4f) cur_a_ = target_a_;
        if (std::fabs(target_b_ - cur_b_) < 1e-4f) cur_b_ = target_b_;
        if (++smooth_tick_ >= kSmoothInterval) {
            smooth_tick_ = 0;
            if (cur_a_ != last_a_ || cur_b_ != last_b_) {
                last_a_ = cur_a_;
                last_b_ = cur_b_;
                A_ = cur_a_;
                B_ = cur_b_;
                recompute();
            }
        }

        const double l = out_l, r = out_r;
        double tl, bl, tr, br;
        if (flip_) {
            tl = biquad(l, tco_, tzl_a_); tl = l - tl;
            bl = biquad(l, bco_, bzl_a_);
            tr = biquad(r, tco_, tzr_a_); tr = r - tr;
            br = biquad(r, bco_, bzr_a_);
        } else {
            tl = biquad(l, tco_, tzl_b_); tl = l - tl;
            bl = biquad(l, bco_, bzl_b_);
            tr = biquad(r, tco_, tzr_b_); tr = r - tr;
            br = biquad(r, bco_, bzr_b_);
        }
        flip_ = !flip_;

        out_l = static_cast<float>(bl * bass_gain_ + tl * treble_gain_);
        out_r = static_cast<float>(br * bass_gain_ + tr * treble_gain_);
    }

private:
    struct Coeffs {
        double b0 = 0.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    static float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

    static Coeffs lowpass(double freq, double q) {
        const double K = std::tan(3.14159265358979323846 * freq);
        const double norm = 1.0 / (1.0 + K / q + K * K);
        Coeffs c;
        c.b0 = K * K * norm;
        c.b1 = 2.0 * c.b0;
        c.b2 = c.b0;
        c.a1 = 2.0 * (K * K - 1.0) * norm;
        c.a2 = (1.0 - K / q + K * K) * norm;
        return c;
    }

    static double biquad(double x, const Coeffs& c, double z[2]) {
        const double y = c.b0 * x + z[0];
        z[0] = c.b1 * x - c.a1 * y + z[1];
        z[1] = c.b2 * x - c.a2 * y;
        return y;
    }

    void recompute() {
        treble_gain_ = std::pow(10.0, ((A_ * 24.0) - 12.0) / 20.0);
        // Move the treble corner gently with gain: 4.41 kHz at 0 dB,
        // about 14 kHz at +12 dB (air), about 1.4 kHz at -12 dB. Scaling
        // linearly by gain pushed +12 dB past 17 kHz, where it was barely
        // audible.
        double tf = (4410.0 * std::pow(treble_gain_, 0.836)) / sr_;
        if (tf > 0.45) tf = 0.45;
        bass_gain_ = std::pow(10.0, ((B_ * 24.0) - 12.0) / 20.0);
        double bf = 8820.0 * std::pow(10.0, -((B_ * 24.0) - 12.0) / 20.0) / sr_;
        if (bf > 0.45) bf = 0.45;
        tco_ = lowpass(tf, 0.4);
        bco_ = lowpass(bf, 0.2);
    }

    static constexpr int kSmoothInterval = 16;
    double sr_ = 44100.0;
    float alpha_ = 0.002f;
    float A_ = 0.5f, B_ = 0.5f;          // coefficients currently in use
    float target_a_ = 0.5f, target_b_ = 0.5f;
    float cur_a_ = 0.5f, cur_b_ = 0.5f;
    float last_a_ = 0.5f, last_b_ = 0.5f;
    int smooth_tick_ = 0;
    double treble_gain_ = 1.0, bass_gain_ = 1.0;
    Coeffs tco_{}, bco_{};
    double tzl_a_[2] = {}, tzl_b_[2] = {}, tzr_a_[2] = {}, tzr_b_[2] = {};
    double bzl_a_[2] = {}, bzl_b_[2] = {}, bzr_a_[2] = {}, bzr_b_[2] = {};
    bool flip_ = false;
};

}  // namespace d50_eq
