// twin_harmonic_1_1_0.h - a FROZEN copy of Twin Harmonic 1.1.0's DSP, for tests only.
//
// SPDX-License-Identifier: MIT
//
// prepare(), reset(), process(), readTargets() and clearAudioState() are TwinHarmonic.cpp 1.1.0 line for line; the
// only change is that parameter reads (get(kX), getInt, getBool) come from a hfet::Settings snapshot instead of the
// framework, and the buffers are passed in. harmonic_engine.h next to it is 1.1.0's file, byte for byte.
// tests/dsp_test.cpp runs this and HarmonicFet 1.2.0 side by side and requires bit-identical output with Bend down.
#ifndef TWIN_HARMONIC_1_1_0_H
#define TWIN_HARMONIC_1_1_0_H

#include "harmonic_engine.h"
#include "dsp/math.h"
#include "dsp/onepole.h"
#include "dsp/smoother.h"
#include "hfet_engine.h"     // for hfet::Settings only

namespace ref110 {

using namespace mpc::dsp;

class TwinHarmonic110
{
public:
    TwinHarmonic110() { twin::CurveTable::get(); }

    void prepare(double sampleRate)
    {
        sr_ = sampleRate;
        Smoother* all[] = {&in_, &out_, &mix_, &dry_, &drive2_, &drive3_, &norm2_, &norm3_,
                           &level2_[0], &level2_[1], &level3_[0], &level3_[1]};
        for (Smoother* s : all) s->setTime(15.0f, sampleRate);
        for (int c = 0; c < 2; ++c) dc_[c].prepare(sampleRate, 10.0f);
        configured_ = false;
    }

    void reset(const hfet::Settings& p)
    {
        readTargets(p);
        Smoother* all[] = {&in_, &out_, &mix_, &dry_, &drive2_, &drive3_, &norm2_, &norm3_,
                           &level2_[0], &level2_[1], &level3_[0], &level3_[1]};
        for (Smoother* s : all) s->snap(s->target());
        clearAudioState();
    }

    void process(const hfet::Settings& p, const float* inL, const float* inR, float* outL, float* outR, int numFrames)
    {
        readTargets(p);

        const bool hq     = p.quality == 1;
        const int  focus2 = p.focus2, focus3 = p.focus3;
        const float shape2 = p.shape2 * 0.01f, shape3 = p.shape3 * 0.01f;
        if (!configured_ || hq != hq_ || focus2 != focus2_ || focus3 != focus3_ || shape2 != shape2_ || shape3 != shape3_)
        {
            if (!configured_ || hq != hq_) clearAudioState();
            hq_ = hq; focus2_ = focus2; focus3_ = focus3; shape2_ = shape2; shape3_ = shape3;
            const double rate = sr_ * (hq ? 2.0 : 1.0);
            setup2_.configure(rate, focus2, shape2);
            setup3_.configure(rate, focus3, shape3);
            configured_ = true;
        }

        const bool serial = p.routing == 1;
        const bool ms     = p.mode == 1;
        const int  solo   = p.solo;

        bool run2[2], run3[2];
        for (int c = 0; c < 2; ++c)
        {
            run2[c] = level2_[c].value() != 0.0f || level2_[c].target() != 0.0f;
            run3[c] = level3_[c].value() != 0.0f || level3_[c].target() != 0.0f;
        }

        for (int i = 0; i < numFrames; ++i)
        {
            const float inGain = in_.process(), outGain = out_.process();
            const float mix = mix_.process(), dryGain = dry_.process();
            const float d2 = drive2_.process(), d3 = drive3_.process();
            const float n2 = norm2_.process(), n3 = norm3_.process();

            const float l = (inL ? inL[i] : 0.0f) * inGain;
            const float r = (inR ? inR[i] : 0.0f) * inGain;
            float x[2];
            if (ms) { x[0] = 0.5f * (l + r); x[1] = 0.5f * (l - r); }
            else    { x[0] = l; x[1] = r; }

            float y[2];
            for (int c = 0; c < 2; ++c)
            {
                const float g2 = level2_[c].process() * n2;
                const float g3 = level3_[c].process() * n3;
                float wet = 0.0f;
                if (run2[c] || run3[c])
                {
                    if (hq_)
                    {
                        float a, b;
                        up_[c].up(x[c], a, b);
                        a = generate(c, a, d2, d3, g2, g3, run2[c], run3[c], serial);
                        b = generate(c, b, d2, d3, g2, g3, run2[c], run3[c], serial);
                        wet = down_[c].down(a, b);
                    }
                    else
                        wet = generate(c, x[c], d2, d3, g2, g3, run2[c], run3[c], serial);
                    wet = dc_[c].process(wet);
                }
                y[c] = x[c] * dryGain + wet * mix;
            }

            float oL, oR;
            if (ms) { oL = y[0] + y[1]; oR = y[0] - y[1]; }
            else    { oL = y[0]; oR = y[1]; }
            if (solo == kSoloMid)       { oL = oR = 0.5f * (oL + oR); }
            else if (solo == kSoloSide) { oL = oR = 0.5f * (oL - oR); }

            outL[i] = sanitize(oL * outGain);
            outR[i] = sanitize(oR * outGain);
        }
    }

private:
    enum { kSoloOff = 0, kSoloDist, kSoloMid, kSoloSide };

    inline float generate(int c, float x, float d2, float d3, float g2, float g3, bool run2, bool run3, bool serial)
    {
        float h2 = 0.0f, h3 = 0.0f;
        if (run2) h2 = gen2_[c].process(x, d2, setup2_, twin::Kind::Even) * g2;
        if (run3) h3 = gen3_[c].process(serial ? x + h2 : x, d3, setup3_, twin::Kind::Odd) * g3;
        return h2 + h3;
    }

    void readTargets(const hfet::Settings& p)
    {
        in_.setTarget(dbToGain(p.inputDb));
        out_.setTarget(dbToGain(p.outputDb));
        mix_.setTarget(p.mix * 0.01f);
        dry_.setTarget(p.solo == kSoloDist ? 0.0f : 1.0f);
        const float g2 = dbToGain(-18.0f + 0.48f * p.drive2);
        const float g3 = dbToGain(6.0f + 0.30f * p.drive3);
        drive2_.setTarget(g2);
        drive3_.setTarget(g3);
        norm2_.setTarget(g2 > 1.0f ? 1.0f / g2 : 1.0f);
        norm3_.setTarget(1.0f / std::sqrt(g3));
        const float lv2 = p.on2 ? dbToGain(p.level2) : 0.0f;
        const float lv3 = p.on3 ? dbToGain(p.level3) : 0.0f;
        const int ch2 = p.chan2, ch3 = p.chan3;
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
        }
    }

    double sr_ = 44100.0;
    bool  configured_ = false, hq_ = true;
    int   focus2_ = 0, focus3_ = 0;
    float shape2_ = -1.0f, shape3_ = -1.0f;
    twin::GeneratorSetup setup2_, setup3_;
    twin::Generator gen2_[2], gen3_[2];
    twin::Halfband  up_[2], down_[2];
    DCBlocker       dc_[2];
    Smoother in_, out_, mix_, dry_, drive2_, drive3_, norm2_, norm3_;
    Smoother level2_[2], level3_[2];
};

} // namespace ref110

#endif
