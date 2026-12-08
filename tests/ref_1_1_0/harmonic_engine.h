// harmonic_engine.h - the two harmonic generators of Twin Harmonic, plus the 2x oversampler.
//
// SPDX-License-Identifier: MIT
//
// The idea: a generator does not distort the signal, it MAKES the distortion products on
// their own, so they can be filtered, levelled and mixed under the untouched dry signal.
//
//   EVEN generator ("2nd"):  e(u) = u^2 / (1 + |u|)
//       An even function of a sine holds only even harmonics (2nd, 4th, ...) and DC. At low
//       drive it is a square law (pure 2nd harmonic, like a FET in its square-law region);
//       pushed hard it bends towards a full-wave rectifier (octave-up "crush").
//
//   ODD generator ("3rd"):   s(u) = cubic soft clip, flat above |u| = 1.5
//       At low drive the only product is the cube (pure 3rd harmonic); pushed hard it clips
//       symmetrically like a back-to-back zener pair (3rd, 5th, 7th ...).
//
// A soft clipper also changes the level of the fundamental, and a square law makes DC that
// follows the signal level. Both are removed with a "describing function": for a sine of
// amplitude A the fundamental gain N(A) of s() and the DC term D(A) of e() are known, so a
// peak follower measures A and the generator subtracts N(A)*u (odd) or D(A) (even). What is
// left is harmonics only. The two curves are tabulated once, indexed by t = A / (1 + A).

#ifndef TWIN_HARMONIC_ENGINE_H
#define TWIN_HARMONIC_ENGINE_H

#include "dsp/biquad.h"

#include <cmath>

namespace twin {

// ---------------------------------------------------------------------------
// The two transfer curves
// ---------------------------------------------------------------------------
inline float evenCurve(float u, float absU) { return u * u / (1.0f + absU); }
inline float oddCurve(float u)
{
    if (u >= 1.5f) return 1.0f;
    if (u <= -1.5f) return -1.0f;
    return u - (4.0f / 27.0f) * u * u * u;
}

// ---------------------------------------------------------------------------
// Describing-function table (built once, shared by every instance)
// ---------------------------------------------------------------------------
class CurveTable
{
public:
    static constexpr int kSize = 256;

    static const CurveTable& get() { static const CurveTable t; return t; }

    // amp = sine amplitude at the curve's input.
    //   evenDc  : DC produced by evenCurve      (subtract it)
    //   oddGain : fundamental gain of oddCurve  (subtract oddGain * u)
    void lookup(float amp, float& evenDc, float& oddGain) const
    {
        const float t = amp / (1.0f + amp);
        float p = t * (float)kSize;
        if (p < 0.0f) p = 0.0f;
        if (p > (float)kSize - 0.001f) p = (float)kSize - 0.001f;
        const int i = (int)p;
        const float f = p - (float)i;
        evenDc  = (dc_[i] + f * (dc_[i + 1] - dc_[i])) * (1.0f + amp);
        oddGain = gain_[i] + f * (gain_[i + 1] - gain_[i]);
    }

private:
    CurveTable()
    {
        const int steps = 512;                       // midpoint rule over a quarter period
        const double halfPi = 1.57079632679489662;
        for (int k = 0; k <= kSize; ++k)
        {
            if (k == 0)     { dc_[k] = 0.0f; gain_[k] = 1.0f; continue; }
            if (k == kSize) { dc_[k] = (float)(1.0 / halfPi); gain_[k] = 0.0f; continue; }   // A -> infinity
            const double t = (double)k / (double)kSize;
            const double A = t / (1.0 - t);
            double dc = 0.0, b1 = 0.0;
            for (int m = 0; m < steps; ++m)
            {
                const double th = halfPi * ((double)m + 0.5) / (double)steps;
                const double sn = std::sin(th);
                const double u = A * sn;
                dc += (double)evenCurve((float)u, (float)u);
                b1 += (double)oddCurve((float)u) * sn;
            }
            dc /= (double)steps;                     // mean of e over a period
            b1 = 2.0 * b1 / (double)steps;           // fundamental amplitude of s(A sin)
            dc_[k]   = (float)(dc / (1.0 + A));      // stored divided by (1 + A) so it stays bounded
            gain_[k] = (float)(b1 / A);
        }
    }

    float dc_[kSize + 1];
    float gain_[kSize + 1];
};

// ---------------------------------------------------------------------------
// 2x oversampling: polyphase IIR half-band (two branches of four 1st-order allpasses).
// No latency to report, about 69 dB of image / alias rejection, transition band 0.01 fs.
// Coefficients: the well-known 8th-order "steep" polyphase set (public domain, musicdsp.org).
// ---------------------------------------------------------------------------
class AllpassBranch
{
public:
    void set(const float* c) { for (int i = 0; i < 4; ++i) a_[i] = c[i]; }
    void reset() { for (int i = 0; i < 4; ++i) x1_[i] = y1_[i] = 0.0f; }
    float process(float x)
    {
        for (int i = 0; i < 4; ++i)
        {
            const float y = a_[i] * (x - y1_[i]) + x1_[i];
            x1_[i] = x; y1_[i] = y;
            x = y;
        }
        return x;
    }
private:
    float a_[4] = {0, 0, 0, 0}, x1_[4] = {0, 0, 0, 0}, y1_[4] = {0, 0, 0, 0};
};

class Halfband
{
public:
    Halfband()
    {
        static const float even[4] = {0.07711507983241622f, 0.4820706250610472f, 0.7968204713315797f, 0.9412514277740471f};
        static const float odd[4]  = {0.2659685265210946f, 0.6651041532634957f, 0.8841015085506159f, 0.9820054141886075f};
        a_.set(even); b_.set(odd);
    }
    void reset() { a_.reset(); b_.reset(); }
    // One sample in, two samples out (as an upsampler).
    void up(float x, float& out0, float& out1) { out0 = a_.process(x); out1 = b_.process(x); }
    // Two samples in, one sample out (as a downsampler). Use a separate instance from up().
    float down(float in0, float in1) { return 0.5f * (a_.process(in1) + b_.process(in0)); }
private:
    AllpassBranch a_, b_;
};

// ---------------------------------------------------------------------------
// One generator, one channel
// ---------------------------------------------------------------------------
enum class Kind { Even, Odd };
enum Focus { kFocusFull = 0, kFocusLow, kFocusMid, kFocusHigh };

constexpr float kFocusLowHz  = 250.0f;    // Low: below this.  Mid: between the two.
constexpr float kFocusHighHz = 3000.0f;   // High: above this.

// Settings shared by both channels of a generator (computed per block).
struct GeneratorSetup
{
    bool useHp = false, useLp = false;
    mpc::dsp::BiquadCoeffs hp, lp;      // focus band
    float release = 0.999f;             // peak follower release, per sample
    float shape = 1.0f;                 // one-pole coefficient of the harmonic lowpass (1 = open)

    // rate = the rate the generator runs at (2x the host rate when oversampling).
    void configure(double rate, int focus, float shapeAmount01)
    {
        useHp = (focus == kFocusMid || focus == kFocusHigh);
        useLp = (focus == kFocusLow || focus == kFocusMid);
        if (useHp) hp = mpc::dsp::BiquadCoeffs::highpass(rate, focus == kFocusMid ? kFocusLowHz : kFocusHighHz);
        if (useLp) lp = mpc::dsp::BiquadCoeffs::lowpass(rate, focus == kFocusLow ? kFocusLowHz : kFocusHighHz);
        release = std::exp(-1.0f / (0.080f * (float)rate));                 // 80 ms
        // Shape 0 % -> 20 kHz (open), 100 % -> 700 Hz. Two cascaded one-poles: a gentle 12 dB/oct.
        const float hz = 20000.0f * std::pow(700.0f / 20000.0f, shapeAmount01);
        const float x = 6.2831853f * hz / (float)rate;
        shape = 1.0f - std::exp(-x);
    }
};

class Generator
{
public:
    void reset() { hp_.reset(); lp_.reset(); env_ = 0.0f; s1_ = s2_ = 0.0f; }

    // x: input sample. drive: linear gain into the curve. Returns the harmonics only.
    float process(float x, float drive, const GeneratorSetup& s, Kind kind)
    {
        if (s.useHp) { hp_.setCoeffs(s.hp); x = hp_.process(x); }
        if (s.useLp) { lp_.setCoeffs(s.lp); x = lp_.process(x); }

        const float u = x * drive;
        const float a = std::fabs(u);
        env_ = a > env_ ? a : env_ * s.release;                // instant attack, slow release

        float evenDc, oddGain;
        CurveTable::get().lookup(env_, evenDc, oddGain);
        const float h = (kind == Kind::Even) ? evenCurve(u, a) - evenDc
                                             : oddCurve(u) - oddGain * u;

        s1_ += s.shape * (h - s1_);
        s2_ += s.shape * (s1_ - s2_);
        return s2_;
    }

private:
    mpc::dsp::Biquad hp_, lp_;
    float env_ = 0.0f, s1_ = 0.0f, s2_ = 0.0f;
};

} // namespace twin

#endif // TWIN_HARMONIC_ENGINE_H
