// HarmonicFet (was Twin Harmonic) - dual harmonic generator (saturation / distortion) for the MPC, by GreasyCratez
//
// SPDX-License-Identifier: MIT
//
// Two independent generators make distortion products that are mixed under the dry signal:
//
//   2ND  even harmonics (a FET-style square law): warm, thick; octave "crush" when pushed.
//   3RD  odd harmonics (a zener-style cubic clip): bright, clear, exciter-like; hard clip when pushed.
//
// The DSP is in hfet_engine.h (no framework, so tests/dsp_test.cpp runs it directly). This file declares the
// parameters and programs, snapshots the parameters once per block, and hands the engine its work.
//
// Threads (1.2.0 crash hardening, see docs/DESIGN.md): the MPC calls prepare() and reset() from its UI thread while
// process() runs, and the framework may also run a lazy prepare() on the audio thread. So prepare() and reset() only
// leave a note in two atomics; process() applies them at the start of the next block, on the audio thread. Nothing
// else touches DSP state from outside process(). No allocation after the constructor, no host calls (except the burst after a preset pick, gc_preset_report.h), no threads, no
// logging in process().

#include "mpc_plugin.h"
#include "gc_preset_report.h"   // the MPC's knobs follow a preset pick
#include "hfet_engine.h"

#include <atomic>
#include <cstdio>
#include <utility>
#include <vector>

class HarmonicFet : public mpc::Plugin
{
public:
    // Parameter order is permanent (projects and the MPC Sample knob mapping use the indices). Append only.
    enum ParamIndex
    {
        kOutput = 0,   // dB   master output (parameter 0: harmless when the host nudges it)
        kInput,        // dB   gain into the whole plugin (dry and generators)
        kMix,          // %    how much of the generated harmonics is added to the dry signal
        k2On,          //      2ND section in / out
        k2Drive,       // %    how hard the 2ND generator is driven
        k2Level,       // dB   level of the 2ND harmonics in the mix
        k2Shape,       // %    lowpass on the 2ND harmonics (0 = open, 100 = dark)
        k2Focus,       //      band the 2ND generator listens to
        k2Chan,        //      channels the 2ND generator works on
        k3On, k3Drive, k3Level, k3Shape, k3Focus, k3Chan,   // the same for the 3RD section
        kRouting,      //      Parallel, or Serial (2ND feeds 3RD)
        kMode,         //      Stereo (L / R) or M/S (Mid / Side)
        kSolo,         //      All, Added (harmonics only), Mid, Side
        kQuality,      //      HQ = 2x oversampled generators, Eco = no oversampling (less CPU)
        // ---- BENT page (1.2.0): every one is inert while Bend is down ----
        kBBias,        // %    Gate Bias: the FET's gate bias starved: gated, sputtering dying-battery fuzz
        kBRect,        // %    Rectify: a full-wave rectifier in front of the generators: octave up
        kBRing,        // %    Ring: the 2ND generator's output ring-modulates the 3RD's
        kBRegen,       // %    Regen: output back into the input through a coupling cap: bounded squeal
        kBBody,        // %    Body: a finger on the FET gate: hum, hiss, crackle, wobble
        kBBloom,       // +-%  Bloom: coupling-cap swap: thin (down) .. blooming lows that swell (up)
        kBRail,        //      Rail: 18V (stock headroom), 9V, Starve
        kBBend,        //      Bend: the master switch (down = the stock plugin, bit for bit)
        kNumParams
    };

    HarmonicFet() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        // The ids (first string) are permanent. Names and captions are what the MPC shows; 1.2.0 renamed
        // "Smooth" -> "Shape" and "Band" -> "Focus" to match the panel.
        const std::vector<std::string> band = {"Full", "Low", "Mid", "High"};
        const std::vector<std::string> chan = {"Both", "L / Mid", "R / Side"};

        addParam(floatParam ("output",  "Output",    -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam ("input",   "Input",     -12.0f, 24.0f, 0.0f, "dB", 1));
        addParam(floatParam ("mix",     "Mix",         0.0f, 100.0f, 100.0f, "%", 0));

        addParam(boolParam  ("on2",     "2nd Harmonic", true));
        addParam(floatParam ("drive2",  "2nd Drive",   0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam ("level2",  "2nd Level", -30.0f, 12.0f, -6.0f, "dB", 1));
        addParam(floatParam ("shape2",  "2nd Shape",   0.0f, 100.0f, 25.0f, "", 0));
        addParam(choiceParam("focus2",  "2nd Focus", band, 0));
        addParam(choiceParam("chan2",   "2nd Works On", chan, 0));

        addParam(boolParam  ("on3",     "3rd Harmonic", true));
        addParam(floatParam ("drive3",  "3rd Drive",   0.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam ("level3",  "3rd Level", -30.0f, 12.0f, -6.0f, "dB", 1));
        addParam(floatParam ("shape3",  "3rd Shape",   0.0f, 100.0f, 25.0f, "", 0));
        addParam(choiceParam("focus3",  "3rd Focus", band, 0));
        addParam(choiceParam("chan3",   "3rd Works On", chan, 0));

        addParam(choiceParam("routing", "Signal Path", {"Parallel", "Serial"}, 0));
        addParam(choiceParam("mode",    "Stereo Mode", {"L / R", "Mid / Side"}, 0));
        addParam(choiceParam("solo",    "Listen To", {"All", "Added", "Mid", "Side"}, 0));
        addParam(choiceParam("quality", "Quality",   {"Eco", "HQ 2x"}, 1));

        addParam(floatParam ("b_bias",  "Gate Bias",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("b_rect",  "Rectify",     0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("b_ring",  "Ring",        0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("b_regen", "Regen",       0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("b_body",  "Body",        0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("b_bloom", "Bloom",    -100.0f, 100.0f, 0.0f, "", 0));
        addParam(choiceParam("b_rail",  "Rail",      {"18V", "9V", "Starve"}, 0));
        addParam(boolParam  ("b_bend",  "Bend",      false));
        if (numParams() != kNumParams) mpc::log("HarmonicFet: parameter count mismatch");

        addPresets();
        hfet::Settings s;
        readSettings(s);
        engine_.reset(s);
    }

    // The host may call these from its UI thread while process() runs: only leave a note.
    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        pendingRate_.store(sampleRate >= 8000.0 && sampleRate <= 768000.0 ? (float)sampleRate : 44100.0f,
                           std::memory_order_release);
        resetPending_.store(true, std::memory_order_release);
    }

    void reset() override { resetPending_.store(true, std::memory_order_release); }

    void process(mpc::ProcessContext& ctx) override
    {
        hfet::Settings s;
        readSettings(s);
        const float rate = pendingRate_.exchange(0.0f, std::memory_order_acq_rel);
        if (rate > 0.0f) engine_.prepare((double)rate);
        if (resetPending_.exchange(false, std::memory_order_acq_rel)) engine_.reset(s);

        if (ctx.outputs == nullptr || ctx.numOutputs < 1 || ctx.outputs[0] == nullptr || ctx.numFrames <= 0) return;
        const float* inL = ctx.inputs != nullptr && ctx.numInputs > 0 ? ctx.inputs[0] : nullptr;
        const float* inR = ctx.inputs != nullptr && ctx.numInputs > 1 ? ctx.inputs[1] : inL;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 && ctx.outputs[1] != nullptr ? ctx.outputs[1] : ctx.outputs[0];
        engine_.process(s, inL, inR, outL, outR, ctx.numFrames);
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        char buf[32];
        if (index == k2Shape || index == k3Shape)
        {   // the corner frequency the percentage stands for
            const float hz = 20000.0f * std::pow(700.0f / 20000.0f, plain * 0.01f);
            if (hz >= 1000.0f) std::snprintf(buf, sizeof(buf), "%.1f kHz", (double)(hz * 0.001f));
            else               std::snprintf(buf, sizeof(buf), "%.0f Hz", (double)hz);
        }
        else if (index == kOutput || index == kInput || index == k2Level || index == k3Level)
            std::snprintf(buf, sizeof(buf), "%.1f dB", (double)plain);
        else if (index == kMix || index == k2Drive || index == k3Drive || (index >= kBBias && index <= kBBody))
            std::snprintf(buf, sizeof(buf), "%.0f %%", (double)plain);
        else if (index == kBBloom)
        {
            const int v = (int)std::lround(plain);
            if (v < 0)      std::snprintf(buf, sizeof(buf), "Thin %d", -v);
            else if (v > 0) std::snprintf(buf, sizeof(buf), "Bloom %d", v);
            else            std::snprintf(buf, sizeof(buf), "Stock");
        }
        else
            return false;
        out = buf;
        return true;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "HarmonicFet";
        info.vendor       = "GreasyCratez";                     // == plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC('G', 'f', '9', 'X');     // == plugin.json "uid" (kept from Twin Harmonic)
        info.version      = 12010;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        // A real tail (1.2.0; was 1 = "none"): the 10 Hz DC blocker on the harmonics decays 60 dB in ~4,850 samples
        // at 44.1 kHz. 6144 covers it with room, so the host never treats the plugin as tail-less.
        info.tailSamples  = 6144;
        return info;
    }

    // One snapshot of every parameter per block. A non-finite value (a host writing garbage) falls back to the
    // default, so no smoother or filter ever sees NaN from a parameter.
    void readSettings(hfet::Settings& s) const
    {
        auto v = [this](int i) { const float x = get(i); return std::isfinite(x) ? x : param(i).def; };
        auto n = [&v](int i) { return (int)std::lround(v(i)); };
        s.outputDb = v(kOutput); s.inputDb = v(kInput); s.mix = v(kMix);
        s.on2 = v(k2On) >= 0.5f; s.drive2 = v(k2Drive); s.level2 = v(k2Level); s.shape2 = v(k2Shape);
        s.focus2 = n(k2Focus); s.chan2 = n(k2Chan);
        s.on3 = v(k3On) >= 0.5f; s.drive3 = v(k3Drive); s.level3 = v(k3Level); s.shape3 = v(k3Shape);
        s.focus3 = n(k3Focus); s.chan3 = n(k3Chan);
        s.routing = n(kRouting); s.mode = n(kMode); s.solo = n(kSolo); s.quality = n(kQuality);
        s.bBias = v(kBBias); s.bRect = v(kBRect); s.bRing = v(kBRing); s.bRegen = v(kBRegen); s.bBody = v(kBBody);
        s.bBloom = v(kBBloom); s.bRail = n(kBRail); s.bend = v(kBBend) >= 0.5f;
    }

    void preset(const char* name, std::vector<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)kNumParams);
        for (int i = 0; i < kNumParams; ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides) v[(size_t)o.first] = o.second;
        addProgram(name, v);
    }

    void addPresets()
    {
        enum { Full = 0, Low, Mid, High };          // Focus
        enum { Both = 0, First, Second };           // Works On
        enum { R18 = 0, R9, Starve };               // Rail
        // 0-7: the 1.1.0 programs, unchanged (saved projects store the program number)
        preset("Init", {});
        preset("Warm Glue",      {{k2Drive, 45}, {k2Level, -4}, {k2Shape, 45}, {k3On, 0}});
        preset("Air Exciter",    {{k2On, 0}, {k3Drive, 55}, {k3Level, -3}, {k3Shape, 5}, {k3Focus, High}});
        preset("Bass Thickener", {{k2Drive, 60}, {k2Level, 0}, {k2Shape, 60}, {k2Focus, Low}, {k3On, 0}});
        preset("Mid Bite",       {{k2Drive, 35}, {k2Level, -9}, {k3Drive, 60}, {k3Level, -4}, {k3Shape, 30}, {k3Focus, Mid}});
        preset("Serial Heat",    {{kRouting, 1}, {k2Drive, 55}, {k2Level, -3}, {k2Shape, 35},
                                  {k3Drive, 55}, {k3Level, -5}, {k3Shape, 40}, {kOutput, -1.5f}});
        preset("Wide Sparkle",   {{kMode, 1}, {k2Chan, First}, {k2Drive, 45}, {k2Level, -6}, {k2Shape, 50}, {k2Focus, Low},
                                  {k3Chan, Second}, {k3Drive, 65}, {k3Level, 0}, {k3Shape, 10}, {k3Focus, High}});
        preset("Crushed Drums",  {{kRouting, 1}, {k2Drive, 85}, {k2Level, 0}, {k2Shape, 55},
                                  {k3Drive, 80}, {k3Level, -2}, {k3Shape, 45}, {kMix, 70}, {kOutput, -4}});
        // 8-12: BENT (1.2.0)
        preset("Bent: Dying Battery", {{k2Drive, 75}, {k2Level, 0}, {k2Shape, 40}, {k3Level, -12},
                                       {kBBend, 1}, {kBBias, 70}, {kBRail, Starve}, {kBBloom, -25}, {kOutput, 2}});
        preset("Bent: Octave Fuzz",   {{k2Drive, 70}, {k2Level, 0}, {k2Shape, 35}, {k3Drive, 55}, {k3Level, -8},
                                       {kBBend, 1}, {kBRect, 85}, {kBRail, R9}, {kOutput, -2}});
        preset("Bent: Ring Bells",    {{kRouting, 1}, {k2Drive, 50}, {k2Level, -3}, {k3Drive, 60}, {k3Level, -3}, {k3Shape, 15},
                                       {kBBend, 1}, {kBRing, 85}, {kBBloom, -40}, {kMix, 90}});
        preset("Bent: Feedback Squeal", {{k2Drive, 60}, {k2Level, -2}, {k3Drive, 50}, {k3Level, -6},
                                         {kBBend, 1}, {kBRegen, 72}, {kBBody, 15}, {kOutput, -3}});
        preset("Bent: Hot Finger",    {{k2Drive, 55}, {k2Level, -2}, {k2Focus, Low}, {k3Drive, 45},
                                       {kBBend, 1}, {kBBody, 70}, {kBBloom, 60}, {kBRail, R9}, {kOutput, -1}});
    }

    hfet::Engine engine_;
    std::atomic<float> pendingRate_{0.0f};       // 0 = nothing pending
    std::atomic<bool>  resetPending_{true};
};

GC_PLUGIN_ENTRY(HarmonicFet)
