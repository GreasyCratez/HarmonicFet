// hfet_engine.h - the whole DSP of HarmonicFet (was Twin Harmonic), without the plugin framework.
//
// SPDX-License-Identifier: MIT
//
// Two generators make distortion products that are mixed under the untouched dry signal:
//
//   2ND (FET)    even harmonics, e(u) = u^2 / (1 + |u|): square law at low drive (pure 2nd), towards a full-wave
//                rectifier (octave "crush") when pushed.
//   3RD (zener)  odd harmonics, s(u) = cubic soft clip, flat above |u| = 1.5: pure 3rd at low drive, a symmetric
//                hard clip when pushed.
//
// A soft clipper also changes the level of the fundamental, and a square law makes DC that follows the signal
// level. Both are removed with a "describing function": for a sine of amplitude A the fundamental gain N(A) of s()
// and the DC term D(A) of e() are known, so a peak follower measures A and the generator subtracts N(A)*u (odd) or
// D(A) (even). What is left is harmonics only. The two curves are tabulated once, indexed by t = A / (1 + A).
//
// Signal path (per channel; L / R, or Mid / Side in M/S mode):
//
//   in -> Input gain -> [M/S encode] --+-------------------------------------------- dry --+
//                                      +-> [2x up] -> Focus -> Drive -> 2ND -> Shape -> Level --+
//                                      |                 (Serial: 3RD also hears what 2ND made)  |
//                                      +-> [2x up] -> Focus -> Drive -> 3RD -> Shape -> Level -(+)
//                                                     [2x down] -> DC block -> x Mix -> (+ dry) |
//                                                     [M/S decode] -> Listen To -> Output -> out
//
// 1.2.0 (HarmonicFet): the stock path is the 1.1.0 arithmetic, unchanged (tests/dsp_test.cpp compares it bit for bit
// with a frozen copy of 1.1.0). New: crash hardening (see docs/DESIGN.md) and the BENT page (Engine::runBlock<true>):
// with Bend down the stock loop runs, so the output is bit-identical to the stock plugin.
//
// Threads: everything in Engine runs on the audio thread. The plugin only hands it a Settings snapshot per block.

#ifndef HFET_ENGINE_H
#define HFET_ENGINE_H

#include "dsp/biquad.h"
#include "dsp/math.h"
#include "dsp/onepole.h"
#include "dsp/smoother.h"

#include <cmath>
#include <cstdint>

namespace hfet {

using mpc::dsp::BiquadCoeffs;
using mpc::dsp::DCBlocker;
using mpc::dsp::Smoother;

// ---------------------------------------------------------------------------------------------------------------
// The two transfer curves (unchanged from 1.1.0)
// ---------------------------------------------------------------------------------------------------------------
inline float evenCurve(float u, float absU) { return u * u / (1.0f + absU); }
inline float oddCurve(float u)
{
    if (u >= 1.5f) return 1.0f;
    if (u <= -1.5f) return -1.0f;
    return u - (4.0f / 27.0f) * u * u * u;
}
// Cubic soft clip with a ceiling of +-1 (used only on the BENT path).
inline float softSat(float u)
{
    if (u >= 1.5f) return 1.0f;
    if (u <= -1.5f) return -1.0f;
    return u - (4.0f / 27.0f) * u * u * u;
}

// ---------------------------------------------------------------------------------------------------------------
// Describing-function table. 1.1.0 kept one in a function-local static; 1.2.0 builds one per engine in the
// constructor (no guard variable on the audio thread). Same numbers.
// ---------------------------------------------------------------------------------------------------------------
class CurveTable
{
public:
    static constexpr int kSize = 256;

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
            dc /= (double)steps;
            b1 = 2.0 * b1 / (double)steps;
            dc_[k]   = (float)(dc / (1.0 + A));
            gain_[k] = (float)(b1 / A);
        }
    }

    // amp = sine amplitude at the curve's input (>= 0).
    void lookup(float amp, float& evenDc, float& oddGain) const
    {
        const float t = amp / (1.0f + amp);
        float p = t * (float)kSize;
        if (!(p >= 0.0f)) p = 0.0f;                  // 1.2.0: also catches NaN (an int cast of NaN is undefined)
        if (p > (float)kSize - 0.001f) p = (float)kSize - 0.001f;
        const int i = (int)p;
        const float f = p - (float)i;
        evenDc  = (dc_[i] + f * (dc_[i + 1] - dc_[i])) * (1.0f + amp);
        oddGain = gain_[i] + f * (gain_[i + 1] - gain_[i]);
    }

private:
    float dc_[kSize + 1];
    float gain_[kSize + 1];
};

// ---------------------------------------------------------------------------------------------------------------
// 2x oversampling: polyphase IIR half-band (two branches of four 1st-order allpasses). No latency to report, about
// 69 dB of image / alias rejection. Coefficients: the 8th-order "steep" polyphase set (public domain, musicdsp.org).
// ---------------------------------------------------------------------------------------------------------------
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
    bool finite() const { float s = 0.0f; for (int i = 0; i < 4; ++i) s += x1_[i] + y1_[i]; return std::isfinite(s); }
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
    void up(float x, float& out0, float& out1) { out0 = a_.process(x); out1 = b_.process(x); }
    float down(float in0, float in1) { return 0.5f * (a_.process(in1) + b_.process(in0)); }
    bool finite() const { return a_.finite() && b_.finite(); }
private:
    AllpassBranch a_, b_;
};

// ---------------------------------------------------------------------------------------------------------------
// One generator, one channel
// ---------------------------------------------------------------------------------------------------------------
enum class Kind { Even, Odd };
enum Focus { kFocusFull = 0, kFocusLow, kFocusMid, kFocusHigh };

constexpr float kFocusLowHz  = 250.0f;    // Low: below this.  Mid: between the two.
constexpr float kFocusHighHz = 3000.0f;   // High: above this.

// Settings shared by both channels of a generator (computed when Focus, Shape or the rate change).
struct GeneratorSetup
{
    bool useHp = false, useLp = false;
    BiquadCoeffs hp, lp;                // focus band
    float release = 0.999f;             // peak follower release, per sample
    float shape = 1.0f;                 // one-pole coefficient of the harmonic lowpass (1 = open)

    void configure(double rate, int focus, float shapeAmount01)
    {
        if (focus < kFocusFull || focus > kFocusHigh) focus = kFocusFull;
        if (!(shapeAmount01 >= 0.0f)) shapeAmount01 = 0.0f;
        if (shapeAmount01 > 1.0f) shapeAmount01 = 1.0f;
        useHp = (focus == kFocusMid || focus == kFocusHigh);
        useLp = (focus == kFocusLow || focus == kFocusMid);
        if (useHp) hp = BiquadCoeffs::highpass(rate, focus == kFocusMid ? kFocusLowHz : kFocusHighHz);
        if (useLp) lp = BiquadCoeffs::lowpass(rate, focus == kFocusLow ? kFocusLowHz : kFocusHighHz);
        release = std::exp(-1.0f / (0.080f * (float)rate));                 // 80 ms
        // Shape 0 % -> 20 kHz (open), 100 % -> 700 Hz. Two cascaded one-poles: a gentle 12 dB/oct.
        const float hz = 20000.0f * std::pow(700.0f / 20000.0f, shapeAmount01);
        const float x = 6.2831853f * hz / (float)rate;
        shape = 1.0f - std::exp(-x);
    }
};

// What the BENT page changes inside a generator (generator rate; all zero = stock).
struct GenBend
{
    float bias = 0.0f;                  // Gate Bias 0..1 (the FET generator only)
    float railMix = 0.0f;               // 0 = 18 V (no rail clip) .. 1 = full rail clip
    float ceilPos = 1.0f, ceilNeg = 1.0f, invPos = 1.0f, invNeg = 1.0f;   // rail ceilings and their inverses
};

class Generator
{
public:
    void reset() { hz1_ = hz2_ = lz1_ = lz2_ = 0.0f; env_ = 0.0f; s1_ = s2_ = 0.0f; }
    bool finite() const { return std::isfinite(hz1_ + hz2_ + lz1_ + lz2_ + env_ + s1_ + s2_); }

    // x: input sample. drive: linear gain into the curve. Returns the harmonics only.
    template <bool Bent>
    float run(float x, float drive, const GeneratorSetup& s, Kind kind, const CurveTable& table, const GenBend* gb)
    {
        // Focus band: the framework's Biquad (transposed direct form II), same arithmetic, coefficients read in place.
        if (s.useHp)
        {
            const float y = s.hp.b0 * x + hz1_;
            hz1_ = s.hp.b1 * x - s.hp.a1 * y + hz2_;
            hz2_ = s.hp.b2 * x - s.hp.a2 * y;
            x = y;
        }
        if (s.useLp)
        {
            const float y = s.lp.b0 * x + lz1_;
            lz1_ = s.lp.b1 * x - s.lp.a1 * y + lz2_;
            lz2_ = s.lp.b2 * x - s.lp.a2 * y;
            x = y;
        }

        float u = x * drive;
        float h;
        if constexpr (!Bent)
        {
            const float a = std::fabs(u);
            env_ = a > env_ ? a : env_ * s.release;                // instant attack, slow release
            float evenDc, oddGain;
            table.lookup(env_, evenDc, oddGain);
            h = (kind == Kind::Even) ? evenCurve(u, a) - evenDc
                                     : oddCurve(u) - oddGain * u;
        }
        else
        {
            // RAIL: the supply limits the stage's swing (asymmetric, like a single-ended FET / zener stage)
            if (gb->railMix > 0.0f)
            {
                const float c = u >= 0.0f ? softSat(u * gb->invPos) * gb->ceilPos : softSat(u * gb->invNeg) * gb->ceilNeg;
                u += gb->railMix * (c - u);
            }
            const float a = std::fabs(u);
            env_ = a > env_ ? a : env_ * s.release;
            float evenDc, oddGain;
            table.lookup(env_, evenDc, oddGain);
            if (kind == Kind::Even)
            {
                // GATE BIAS: the FET's gate bias starved towards pinch-off. The operating point slides up the
                // signal (relative to its own peak), so only the tops of one half get through: gated, spitty pulses.
                float ub = u - gb->bias * 0.85f * env_;
                if (ub < 0.0f) ub *= 1.0f - 0.92f * gb->bias;
                h = evenCurve(ub, std::fabs(ub)) - evenDc * (1.0f - gb->bias);
            }
            else
                h = oddCurve(u) - oddGain * u;
        }

        s1_ += s.shape * (h - s1_);
        s2_ += s.shape * (s1_ - s2_);
        return s2_;
    }

    float process(float x, float drive, const GeneratorSetup& s, Kind kind, const CurveTable& table)
    {
        return run<false>(x, drive, s, kind, table, nullptr);
    }

private:
    float hz1_ = 0.0f, hz2_ = 0.0f, lz1_ = 0.0f, lz2_ = 0.0f;   // focus biquads (TDF-II state)
    float env_ = 0.0f, s1_ = 0.0f, s2_ = 0.0f;
};

// ---------------------------------------------------------------------------------------------------------------
// Settings: plain parameter values, one snapshot per block
// ---------------------------------------------------------------------------------------------------------------
enum { kSoloOff = 0, kSoloDist, kSoloMid, kSoloSide };
enum { kRail18 = 0, kRail9, kRailStarve };

struct Settings
{
    float outputDb = 0.0f, inputDb = 0.0f, mix = 100.0f;
    bool  on2 = true;  float drive2 = 40.0f, level2 = -6.0f, shape2 = 25.0f; int focus2 = 0, chan2 = 0;
    bool  on3 = true;  float drive3 = 40.0f, level3 = -6.0f, shape3 = 25.0f; int focus3 = 0, chan3 = 0;
    int   routing = 0, mode = 0, solo = 0, quality = 1;
    // BENT (all in %, Bloom -100..+100)
    float bBias = 0.0f, bRect = 0.0f, bRing = 0.0f, bRegen = 0.0f, bBody = 0.0f, bBloom = 0.0f;
    int   bRail = kRail18;
    bool  bend = false;
};

// ---------------------------------------------------------------------------------------------------------------
// The engine
// ---------------------------------------------------------------------------------------------------------------
class Engine
{
public:
    static constexpr int kControlRate = 32;                       // BENT control-rate period (host samples)
    static constexpr float kInputLimit = 64.0f;                   // +36 dBFS: anything beyond is clamped, NaN -> 0

    Engine()
        : bendList_{&bBias_, &bRect_, &bRing_, &bRegen_, &bBody_, &bThin_, &bBloom_, &bRail_, &bStarve_}
    {
        prepare(44100.0);
        clearBend();
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Audio thread only (the plugin defers the host's prepare to the start of a block).
    void prepare(double rate)
    {
        if (!(rate >= 8000.0 && rate <= 768000.0)) rate = 44100.0;
        sr_ = rate;
        Smoother* all[] = {&in_, &out_, &mix_, &dry_, &drive2_, &drive3_, &norm2_, &norm3_,
                           &level2_[0], &level2_[1], &level3_[0], &level3_[1]};
        for (Smoother* s : all) s->setTime(15.0f, rate);
        for (int c = 0; c < 2; ++c) dc_[c].prepare(rate, 10.0f);
        configured_ = false;
        prepareBend();
    }

    // Audio thread only: snap the smoothers to the settings and clear every filter (1.1.0's reset()).
    void reset(const Settings& s)
    {
        readTargets(s);
        Smoother* all[] = {&in_, &out_, &mix_, &dry_, &drive2_, &drive3_, &norm2_, &norm3_,
                           &level2_[0], &level2_[1], &level3_[0], &level3_[1]};
        for (Smoother* sm : all) sm->snap(sm->target());
        clearAudioState();
        clearBend();
        readBendTargets(s);
        for (Smoother* sm : bendSmoothers()) sm->snap(sm->target());
        bentActive_ = s.bend;
    }

    // In place is fine: input frame i is read before output frame i is written.
    void process(const Settings& s, const float* inL, const float* inR, float* outL, float* outR, int numFrames)
    {
        if (numFrames <= 0 || outL == nullptr || outR == nullptr) return;
        readTargets(s);

        const bool hq     = s.quality == 1;
        const int  focus2 = s.focus2, focus3 = s.focus3;
        const float shape2 = s.shape2 * 0.01f, shape3 = s.shape3 * 0.01f;
        if (!configured_ || hq != hq_ || focus2 != focus2_ || focus3 != focus3_ || shape2 != shape2_ || shape3 != shape3_)
        {
            if (!configured_ || hq != hq_) clearAudioState();   // the generators change rate
            hq_ = hq; focus2_ = focus2; focus3_ = focus3; shape2_ = shape2; shape3_ = shape3;
            const double rate = sr_ * (hq ? 2.0 : 1.0);
            setup2_.configure(rate, focus2, shape2);
            setup3_.configure(rate, focus3, shape3);
            configured_ = true;
        }

        Block b;
        b.serial = s.routing == 1;
        b.ms     = s.mode == 1;
        b.solo   = s.solo;
        for (int c = 0; c < 2; ++c)
        {
            b.run2[c] = level2_[c].value() != 0.0f || level2_[c].target() != 0.0f;
            b.run3[c] = level3_[c].value() != 0.0f || level3_[c].target() != 0.0f;
        }

        // BENT: the bent loop runs while Bend is up and until every bend has glided back to zero after it goes down.
        if (s.bend && !bentActive_) { clearBend(); bentActive_ = true; }
        readBendTargets(s);
        if (bentActive_ && !s.bend && bendIdle()) { bentActive_ = false; clearBend(); }

        if (bentActive_) runBlock<true>(b, inL, inR, outL, outR, numFrames);
        else             runBlock<false>(b, inL, inR, outL, outR, numFrames);

        selfHeal();
    }

    bool bentActive() const { return bentActive_; }
    double sampleRate() const { return sr_; }

private:
    struct Block { bool serial = false, ms = false; int solo = 0; bool run2[2] = {false, false}, run3[2] = {false, false}; };

    static float cleanInput(float x)
    {
        if (x >= -kInputLimit && x <= kInputLimit) return x;
        if (x > kInputLimit) return kInputLimit;
        if (x < -kInputLimit) return -kInputLimit;
        return 0.0f;                                    // NaN
    }

    // ---- the per-sample loop. Bent == false is the 1.1.0 loop, expression for expression. ----
    template <bool Bent>
    void runBlock(const Block& b, const float* inL, const float* inR, float* outL, float* outR, int numFrames)
    {
        for (int i = 0; i < numFrames; ++i)
        {
            const float inGain = in_.process(), outGain = out_.process();
            const float mix = mix_.process(), dryGain = dry_.process();
            float d2 = drive2_.process(), d3 = drive3_.process();
            const float n2 = norm2_.process(), n3 = norm3_.process();

            const float l = cleanInput(inL ? inL[i] : 0.0f) * inGain;
            const float r = cleanInput(inR ? inR[i] : 0.0f) * inGain;
            float x[2];
            if (b.ms) { x[0] = 0.5f * (l + r); x[1] = 0.5f * (l - r); }
            else      { x[0] = l; x[1] = r; }

            float y[2];
            if constexpr (!Bent)
            {
                for (int c = 0; c < 2; ++c)
                {
                    const float g2 = level2_[c].process() * n2;
                    const float g3 = level3_[c].process() * n3;
                    float wet = 0.0f;
                    if (b.run2[c] || b.run3[c])
                    {
                        if (hq_)
                        {
                            float a, bb;
                            up_[c].up(x[c], a, bb);
                            a  = generate(c, a,  d2, d3, g2, g3, b.run2[c], b.run3[c], b.serial);
                            bb = generate(c, bb, d2, d3, g2, g3, b.run2[c], b.run3[c], b.serial);
                            wet = down_[c].down(a, bb);
                        }
                        else
                            wet = generate(c, x[c], d2, d3, g2, g3, b.run2[c], b.run3[c], b.serial);
                        wet = dc_[c].process(wet);
                    }
                    wetLast_[c] = wet;
                    y[c] = x[c] * dryGain + wet * mix;
                }
            }
            else
            {
                bentSample(b, x, y, d2, d3, n2, n3, mix, dryGain);
            }

            float oL, oR;
            if (b.ms) { oL = y[0] + y[1]; oR = y[0] - y[1]; }
            else      { oL = y[0]; oR = y[1]; }
            if (b.solo == kSoloMid)       { oL = oR = 0.5f * (oL + oR); }
            else if (b.solo == kSoloSide) { oL = oR = 0.5f * (oL - oR); }

            if constexpr (Bent) bentOutput(oL, oR);

            outL[i] = mpc::dsp::sanitize(oL * outGain);
            outR[i] = mpc::dsp::sanitize(oR * outGain);
        }
    }

    // Both generators of one channel, at the generator rate (stock). Returns the levelled harmonics.
    inline float generate(int c, float x, float d2, float d3, float g2, float g3, bool run2, bool run3, bool serial)
    {
        float h2 = 0.0f, h3 = 0.0f;
        if (run2) h2 = gen2_[c].run<false>(x, d2, setup2_, Kind::Even, table_, nullptr) * g2;
        if (run3) h3 = gen3_[c].run<false>(serial ? x + h2 : x, d3, setup3_, Kind::Odd, table_, nullptr) * g3;
        return h2 + h3;
    }

    // Parameter values -> smoother targets (cheap; once per block). Unchanged from 1.1.0.
    void readTargets(const Settings& s)
    {
        using mpc::dsp::dbToGain;
        in_.setTarget(dbToGain(s.inputDb));
        out_.setTarget(dbToGain(s.outputDb));
        mix_.setTarget(s.mix * 0.01f);
        dry_.setTarget(s.solo == kSoloDist ? 0.0f : 1.0f);

        // Drive: the 2ND generator runs from -18 to +30 dB, the 3RD (a cube: it needs more level before it speaks)
        // from +6 to +36 dB. The output is scaled back so that turning Drive up changes the character more than the
        // volume.
        const float g2 = dbToGain(-18.0f + 0.48f * s.drive2);
        const float g3 = dbToGain(6.0f + 0.30f * s.drive3);
        drive2_.setTarget(g2);
        drive3_.setTarget(g3);
        norm2_.setTarget(g2 > 1.0f ? 1.0f / g2 : 1.0f);
        norm3_.setTarget(1.0f / std::sqrt(g3));

        const float lv2 = s.on2 ? dbToGain(s.level2) : 0.0f;
        const float lv3 = s.on3 ? dbToGain(s.level3) : 0.0f;
        const int ch2 = s.chan2, ch3 = s.chan3;     // 0 both, 1 first, 2 second
        for (int c = 0; c < 2; ++c)
        {
            level2_[c].setTarget(ch2 == 0 || ch2 == c + 1 ? lv2 : 0.0f);
            level3_[c].setTarget(ch3 == 0 || ch3 == c + 1 ? lv3 : 0.0f);
        }
    }

    void clearAudioState()
    {
        for (int c = 0; c < 2; ++c)
        {
            gen2_[c].reset(); gen3_[c].reset();
            up_[c].reset(); down_[c].reset(); dc_[c].reset();
            wetLast_[c] = 0.0f;
        }
    }

    // Non-finite state heals itself: whatever went bad is cleared on its own (a few floats), never the lot.
    void selfHeal()
    {
        for (int c = 0; c < 2; ++c)
        {
            if (!gen2_[c].finite()) gen2_[c].reset();
            if (!gen3_[c].finite()) gen3_[c].reset();
            if (!up_[c].finite()) up_[c].reset();
            if (!down_[c].finite()) down_[c].reset();
            if (!std::isfinite(wetLast_[c])) { dc_[c].reset(); wetLast_[c] = 0.0f; }
        }
        Smoother* all[] = {&in_, &out_, &mix_, &dry_, &drive2_, &drive3_, &norm2_, &norm3_,
                           &level2_[0], &level2_[1], &level3_[0], &level3_[1]};
        for (Smoother* sm : all)
            if (!std::isfinite(sm->value())) sm->snap(std::isfinite(sm->target()) ? sm->target() : 0.0f);
        if (bentActive_ && !bendFinite()) clearBend();
    }

    // =============================================================================================================
    // BENT
    // =============================================================================================================
    struct BendChan
    {
        float thinLp = 0.0f, bloomLp = 0.0f;        // coupling-cap splits (Bloom)
        float charge = 0.0f;                        // blocking charge (Bloom +)
        float env = 0.0f;                           // peak follower for the gate and the sag
        float gate = 1.0f, gateTarget = 1.0f;       // Gate Bias / Starve sputter gate
        float dmul = 1.0f, dmulStep = 0.0f;         // drive multiplier (Body wobble x Bloom blocking), per sample
        float rectDc = 0.0f;                        // rectifier DC tracker (generator rate)
        float fbHpLp = 0.0f, svfLow = 0.0f, svfBand = 0.0f, wetPrev = 0.0f;   // Regen loop
        float noiseLp = 0.0f;                       // Body noise
        bool  open = true;
        int   drop = 0;                             // sputter: control ticks left with the gate shut
    };

    struct SmootherRange
    {
        Smoother* const* p;
        Smoother* const* begin() const { return p; }
        Smoother* const* end() const { return p + kBendSmoothers; }
    };
    SmootherRange bendSmoothers() const { return SmootherRange{bendList_}; }

    void prepareBend()
    {
        for (Smoother* sm : bendSmoothers()) sm->setTime(20.0f, sr_);
        ceilPos_.setTime(20.0f, sr_); ceilNeg_.setTime(20.0f, sr_); ceilOut_.setTime(20.0f, sr_);
        const float fs = (float)sr_;
        thinCoef_  = 1.0f - std::exp(-6.2831853f * 700.0f / fs);    // Bloom - : coupling cap -> 700 Hz high-pass
        bloomCoef_ = 1.0f - std::exp(-6.2831853f * 150.0f / fs);    // Bloom + : the lows that bloom
        fbHpCoef_  = 1.0f - std::exp(-6.2831853f * 120.0f / fs);    // Regen coupling cap
        noiseCoef_ = 1.0f - std::exp(-6.2831853f * 3500.0f / fs);   // Body: hiss from the finger
        envRel_    = std::exp(-1.0f / (0.030f * fs));                // gate envelope release 30 ms
        chargeRel_ = std::exp(-1.0f / (0.400f * fs));                // blocking charge leaks in ~400 ms
        gateCoef_  = 1.0f - std::exp(-1.0f / (0.0004f * fs));        // gate edges: 0.4 ms (crackly, not clicky)
        rectCoef_  = 1.0f - std::exp(-6.2831853f * 12.0f / (fs * 2.0f));
        const float w = 6.2831853f * 50.0f / fs;                     // 50 Hz mains hum
        humCos_ = std::cos(w); humSin_ = std::sin(w);
        svfFreq_ = -1.0f;
        tick_ = 0;
    }

    void clearBend()
    {
        for (BendChan& bc : bend_) bc = BendChan();
        humS_ = 0.0f; humC_ = 1.0f;
        wob_ = 0.0f; wobTarget_ = 0.0f; pressure_ = 0.4f; sag_ = 1.0f;
        rng_ = 0x9E3779B9u;
        tick_ = 0;
        for (Smoother* sm : bendSmoothers()) sm->snap(0.0f);
        ceilPos_.snap(1.25f); ceilNeg_.snap(1.7f); ceilOut_.snap(1.1f);
    }

    bool bendFinite() const
    {
        float s = humS_ + humC_ + wob_ + sag_;
        for (const BendChan& bc : bend_)
            s += bc.thinLp + bc.bloomLp + bc.charge + bc.env + bc.gate + bc.dmul + bc.dmulStep + bc.rectDc + bc.fbHpLp +
                 bc.svfLow + bc.svfBand + bc.wetPrev + bc.noiseLp;
        return std::isfinite(s);
    }

    // Every bend has glided to exactly zero (the smoothers snap) and the rail is out.
    bool bendIdle()
    {
        for (Smoother* sm : bendSmoothers())
            if (sm->value() != 0.0f || sm->target() != 0.0f) return false;
        return true;
    }

    void readBendTargets(const Settings& s)
    {
        auto pct = [](float v) { return v != v ? 0.0f : mpc::dsp::clamp(v * 0.01f, 0.0f, 1.0f); };
        const float on = s.bend ? 1.0f : 0.0f;
        const float bloom = s.bBloom != s.bBloom ? 0.0f : mpc::dsp::clamp(s.bBloom * 0.01f, -1.0f, 1.0f);
        bBias_.setTarget(on * pct(s.bBias));
        bRect_.setTarget(on * pct(s.bRect));
        bRing_.setTarget(on * pct(s.bRing));
        bRegen_.setTarget(on * pct(s.bRegen));
        bBody_.setTarget(on * pct(s.bBody));
        bThin_.setTarget(on * (bloom < 0.0f ? -bloom : 0.0f));
        bBloom_.setTarget(on * (bloom > 0.0f ? bloom : 0.0f));
        bRail_.setTarget(on * (s.bRail != kRail18 ? 1.0f : 0.0f));
        bStarve_.setTarget(on * (s.bRail == kRailStarve ? 1.0f : 0.0f));
        railMode_ = s.bRail;
    }

    uint32_t rand32()
    {
        uint32_t x = rng_;
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        rng_ = x;
        return x;
    }
    float rand01() { return (float)(rand32() >> 8) * (1.0f / 16777216.0f); }
    float randBi() { return rand01() * 2.0f - 1.0f; }

    // Every kControlRate host samples: random walks, gate decisions, sag, blocking gain, the squeal filter.
    void controlTick()
    {
        const float bias = bBias_.value(), body = bBody_.value(), bloom = bBloom_.value(), starve = bStarve_.value();
        const float regen = bRegen_.value();

        // Body: the finger's pressure wanders, crackles now and then; its capacitance wobbles the bias (drive).
        wobTarget_ += 0.22f * randBi();
        wobTarget_ = mpc::dsp::clamp(wobTarget_, -1.0f, 1.0f);
        wob_ += 0.08f * (wobTarget_ - wob_);
        pressure_ += 0.10f * (0.45f + 0.25f * randBi() - pressure_);
        if (rand01() < 0.02f * body) pressure_ = 1.6f;                       // a scratchy contact
        const float wobGain = 1.0f + 0.85f * body * wob_;                     // x0.15 .. x1.85 at full Body

        // Starve: the rail sags under load and recovers slowly.
        float envMax = bend_[0].env > bend_[1].env ? bend_[0].env : bend_[1].env;
        if (envMax > 4.0f) envMax = 4.0f;
        const float sagTarget = 1.0f / (1.0f + 4.0f * starve * envMax);          // >= 1/17
        sag_ += (sagTarget < sag_ ? 0.5f : 0.04f) * (sagTarget - sag_);
        if (railMode_ == kRail9) { ceilPos_.setTarget(1.25f); ceilNeg_.setTarget(1.7f); ceilOut_.setTarget(1.1f); }
        else if (railMode_ == kRailStarve)
        {
            ceilPos_.setTarget(0.5f * sag_); ceilNeg_.setTarget(0.75f * sag_); ceilOut_.setTarget(0.42f * sag_ + 0.06f);
        }

        // Gate Bias + Starve: a gate that shuts below a threshold and sputters near it (dying battery).
        const float thr = bias * bias * 0.30f + starve * 0.05f;
        for (BendChan& bc : bend_)
        {
            if (thr <= 0.0f) { bc.open = true; bc.drop = 0; bc.gateTarget = 1.0f; }
            else
            {
                bc.open = bc.env > (bc.open ? 0.7f * thr : thr);
                if (bc.drop > 0) --bc.drop;
                else if (bc.open && bc.env < 3.0f * thr)
                {
                    const float closeness = 1.0f - (bc.env - thr) / (2.0f * thr);   // 1 at the threshold
                    if (rand01() < (0.45f * bias + 0.35f * starve) * mpc::dsp::clamp(closeness, 0.0f, 1.0f))
                        bc.drop = 1 + (int)(rand32() % 3u);
                }
                bc.gateTarget = (bc.open && bc.drop == 0) ? 1.0f : 0.0f;
            }
            // Bloom +: the coupling cap charges on loud notes and pulls the bias: notes start choked and swell back.
            const float block = 1.0f / (1.0f + 5.0f * bloom * bc.charge);
            const float target = wobGain * block;
            bc.dmulStep = (target - bc.dmul) * (1.0f / (float)kControlRate);
        }

        // Regen: the squeal's pitch follows the knob (an LC-ish resonance in the feedback path).
        const float f = 900.0f + 2600.0f * regen;
        if (f != svfFreq_)
        {
            svfFreq_ = f;
            float fc = f;
            if (fc > 0.18f * (float)sr_) fc = 0.18f * (float)sr_;
            svfF_ = 2.0f * std::sin(3.14159265f * fc / (float)sr_);
        }
        regenGain_ = 2.2f * regen * regen;

        // keep the hum oscillator on its circle
        const float g = 1.5f - 0.5f * (humS_ * humS_ + humC_ * humC_);
        humS_ *= g; humC_ *= g;
        bodyPressure_ = pressure_;
    }

    void bentSample(const Block& b, const float* x, float* y, float d2, float d3, float n2, float n3, float mix, float dryGain)
    {
        if (tick_ == 0) controlTick();
        if (++tick_ >= kControlRate) tick_ = 0;

        const float bias = bBias_.process(), rect = bRect_.process(), ring = bRing_.process(), regen = bRegen_.process();
        const float body = bBody_.process(), thin = bThin_.process(), bloom = bBloom_.process();
        const float rail = bRail_.process(), starve = bStarve_.process();
        GenBend gb;
        gb.bias = bias;
        gb.railMix = rail;
        gb.ceilPos = ceilPos_.process(); gb.ceilNeg = ceilNeg_.process();
        gb.invPos = 1.0f / gb.ceilPos;  gb.invNeg = 1.0f / gb.ceilNeg;
        railOutCeil_ = ceilOut_.process();
        railOutMix_ = rail;

        // Body: 50 Hz mains hum through the finger (a buzzy, half-rectified hum) plus hiss
        const float hs = humS_ * humCos_ + humC_ * humSin_;
        humC_ = humC_ * humCos_ - humS_ * humSin_;
        humS_ = hs;
        humBuzz_ = hs + 0.45f * hs * hs * hs + 0.35f * (std::fabs(hs) - 0.63f);
        humOut_ = body * body * 0.006f * humBuzz_;

        const float gateDepth = bias > 0.85f * starve ? bias : 0.85f * starve;
        for (int c = 0; c < 2; ++c)
        {
            BendChan& bc = bend_[c];
            const float lv2 = level2_[c].process(), lv3 = level3_[c].process();

            // BLOOM: the coupling cap. Down: a smaller cap thins the whole path. Up: a bigger one lets the lows bloom.
            bc.thinLp += thinCoef_ * (x[c] - bc.thinLp);
            bc.bloomLp += bloomCoef_ * (x[c] - bc.bloomLp);
            const float xd = x[c] - thin * bc.thinLp + 0.6f * bloom * bc.bloomLp;

            // the gate's envelope
            const float ax = std::fabs(xd);
            bc.env = ax > bc.env ? ax : bc.env * envRel_;

            // BODY: hum, hiss and crackle on the FET gate
            bc.noiseLp += noiseCoef_ * (randBi() - bc.noiseLp);
            const float bodyIn = body * (0.10f * humBuzz_ * (0.5f + bodyPressure_) + 0.05f * bc.noiseLp * bodyPressure_);

            // REGEN: the output back into the input through a coupling cap and a resonance
            bc.fbHpLp += fbHpCoef_ * (bc.wetPrev - bc.fbHpLp);
            const float hpOut = bc.wetPrev - bc.fbHpLp;
            bc.svfLow += svfF_ * bc.svfBand;
            const float high = hpOut - bc.svfLow - 0.22f * bc.svfBand;
            bc.svfBand += svfF_ * high;
            const float fb = 0.8f * softSat(regenGain_ * bc.svfBand);

            float genIn = xd + 1.2f * bloom * bc.bloomLp + bodyIn + regen * fb;
            const float ag = std::fabs(genIn);
            bc.charge = ag > bc.charge ? bc.charge + 0.02f * (ag - bc.charge) : bc.charge * chargeRel_;

            bc.dmul += bc.dmulStep;
            const float dm = bc.dmul;
            float wet = 0.0f;
            if (b.run2[c] || b.run3[c])
            {
                if (hq_)
                {
                    float a, bb;
                    up_[c].up(genIn, a, bb);
                    a  = generateBent(c, a,  d2 * dm, d3 * dm, n2, n3, lv2, lv3, b, rect, ring, gb);
                    bb = generateBent(c, bb, d2 * dm, d3 * dm, n2, n3, lv2, lv3, b, rect, ring, gb);
                    wet = down_[c].down(a, bb);
                }
                else
                    wet = generateBent(c, genIn, d2 * dm, d3 * dm, n2, n3, lv2, lv3, b, rect, ring, gb);
                wet = dc_[c].process(wet);
            }
            wet += 0.5f * regen * fb;                                 // the loop's own voice: feedback squeal
            if (regen > 0.0f) wet += regen * (2.5f * softSat(wet * 0.4f) - wet);   // the loop stays bounded
            bc.wetPrev = wet;
            wetLast_[c] = wet;

            bc.gate += gateCoef_ * (bc.gateTarget - bc.gate);
            const float gateGain = 1.0f - gateDepth * (1.0f - bc.gate);
            y[c] = (xd * dryGain + wet * mix) * gateGain;
        }
    }

    // One channel's generators on the BENT path (generator rate).
    inline float generateBent(int c, float x, float d2, float d3, float n2, float n3, float lv2, float lv3,
                              const Block& b, float rect, float ring, const GenBend& gb)
    {
        BendChan& bc = bend_[c];
        // RECTIFY: a full-wave rectifier in front of the generators: the octave above, then its harmonics
        const float ax = std::fabs(x);
        bc.rectDc += rectCoef_ * (ax - bc.rectDc);
        const float oct = ax - bc.rectDc;
        const float xg = x + rect * (2.0f * oct - x);

        float hn2 = 0.0f, hn3 = 0.0f;
        if (b.run2[c]) hn2 = gen2_[c].run<true>(xg, d2, setup2_, Kind::Even, table_, &gb) * n2;
        const float h2 = hn2 * lv2;
        if (b.run3[c]) hn3 = gen3_[c].run<true>(b.serial ? xg + h2 : xg, d3, setup3_, Kind::Odd, table_, &gb) * n3;
        const float h3 = hn3 * lv3;
        float out = h2 + h3 + rect * 0.7f * (lv2 > lv3 ? lv2 : lv3) * oct;

        // RING: the FET's output times the zener's (an input stands in for a section that is off)
        if (ring > 0.0f)
        {
            const float m = b.run2[c] ? hn2 : xg;
            const float k = b.run3[c] ? hn3 : xg;
            const float lv = lv2 > lv3 ? lv2 : lv3;
            const float rm = 1.6f * softSat(6.0f * m * k) * lv;
            out += ring * (rm - 0.6f * out);
        }
        return out;
    }

    void bentOutput(float& oL, float& oR)
    {
        // RAIL 9 V / Starve: the whole stage runs out of headroom (lopsided: the low side has a little more room)
        if (railOutMix_ > 0.0f)
        {
            const float c = railOutCeil_, inv = 1.0f / railOutCeil_;
            const float cl = oL >= 0.0f ? c * softSat(oL * inv) : 1.15f * c * softSat(oL * inv * (1.0f / 1.15f));
            const float cr = oR >= 0.0f ? c * softSat(oR * inv) : 1.15f * c * softSat(oR * inv * (1.0f / 1.15f));
            oL += railOutMix_ * (cl - oL);
            oR += railOutMix_ * (cr - oR);
        }
        oL += humOut_;
        oR += humOut_;
    }

    // ----- state -----
    double sr_ = 44100.0;
    CurveTable table_;

    // settings the per-block code watches for changes
    bool  configured_ = false, hq_ = true;
    int   focus2_ = 0, focus3_ = 0;
    float shape2_ = -1.0f, shape3_ = -1.0f;

    GeneratorSetup setup2_, setup3_;
    Generator gen2_[2], gen3_[2];
    Halfband  up_[2], down_[2];
    DCBlocker dc_[2];
    float wetLast_[2] = {0.0f, 0.0f};

    Smoother in_, out_, mix_, dry_, drive2_, drive3_, norm2_, norm3_;
    Smoother level2_[2], level3_[2];

    // BENT
    bool bentActive_ = false;
    int railMode_ = kRail18;
    Smoother bBias_, bRect_, bRing_, bRegen_, bBody_, bThin_, bBloom_, bRail_, bStarve_;
    static constexpr int kBendSmoothers = 9;
    Smoother* const bendList_[kBendSmoothers];
    Smoother ceilPos_, ceilNeg_, ceilOut_;
    BendChan bend_[2];
    uint32_t rng_ = 0x9E3779B9u;
    int tick_ = 0;
    float thinCoef_ = 0.1f, bloomCoef_ = 0.02f, fbHpCoef_ = 0.02f, noiseCoef_ = 0.4f, envRel_ = 0.999f, chargeRel_ = 0.9999f;
    float gateCoef_ = 0.05f, rectCoef_ = 0.001f;
    float humCos_ = 1.0f, humSin_ = 0.0f, humS_ = 0.0f, humC_ = 1.0f, humBuzz_ = 0.0f, humOut_ = 0.0f;
    float wob_ = 0.0f, wobTarget_ = 0.0f, pressure_ = 0.4f, bodyPressure_ = 0.4f, sag_ = 1.0f;
    float svfFreq_ = -1.0f, svfF_ = 0.2f, regenGain_ = 0.0f;
    float railOutCeil_ = 1.1f, railOutMix_ = 0.0f;
};

} // namespace hfet

#endif // HFET_ENGINE_H
