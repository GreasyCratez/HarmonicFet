// DSP tests for src/hfet_engine.h (no plugin framework). Build: tools/run_tests.py.
//
//   1. Stock = 1.1.0: with Bend down, HarmonicFet 1.2.0 is bit-identical to a frozen copy of Twin Harmonic 1.1.0
//      (tests/ref_1_1_0), across modes, block sizes and parameter moves. So the crash hardening and the BENT page
//      change nothing for existing projects.
//   2. Bend down ignores every bend knob (bit-identical).
//   3. Bend up: every combination finite and bounded; each bend audibly changes the sound and does what it says.
//   4. Hardening: NaN / inf / huge input, odd sample rates and block sizes: finite output, and the stock path recovers.
//   5. The generators still make what they promise (2ND even only, 3RD odd only), and CPU.
#include "hfet_engine.h"
#include "ref_1_1_0/twin_harmonic_1_1_0.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

using hfet::Engine;
using hfet::Settings;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const double FS = 44100.0;
static const float TWO_PI = 6.2831853071795864f;

// A test signal with some life in it: a gliding two-voice tone, a decaying "drum" every 0.25 s, a little noise.
struct Source
{
    uint32_t rng = 12345u;
    double ph1 = 0, ph2 = 0;
    float sample(long t, int ch)
    {
        rng = rng * 1664525u + 1013904223u;
        const float noise = ((float)(rng >> 9) * (1.0f / 4194304.0f) - 1.0f) * 0.02f;
        const double f1 = 110.0 * std::pow(2.0, 3.0 * (double)(t % 88200) / 88200.0);
        ph1 += f1 / FS; ph2 += 1.5 * f1 / FS * (ch ? 1.003 : 1.0);
        const float drum = (float)std::exp(-(double)(t % 11025) / 900.0) * (float)std::sin(TWO_PI * 60.0 * (double)(t % 11025) / FS);
        return 0.35f * (float)std::sin(TWO_PI * ph1) + 0.2f * (float)std::sin(TWO_PI * ph2) + 0.4f * drum + noise;
    }
};

static float sineAt(long t, float hz, float a) { return a * std::sin(TWO_PI * hz * (float)t / (float)FS); }

template <class P>
static void render(P& proc, const Settings& s, std::vector<float>& L, std::vector<float>& R, long n, int block,
                   float (*src)(long, int) = nullptr, long t0 = 0)
{
    Source gen;
    L.assign((size_t)n, 0.0f); R.assign((size_t)n, 0.0f);
    std::vector<float> a((size_t)block), b((size_t)block);
    for (long i = 0; i < n; i += block)
    {
        const int m = (int)std::min<long>(block, n - i);
        for (int k = 0; k < m; ++k)
        {
            a[(size_t)k] = src ? src(t0 + i + k, 0) : gen.sample(t0 + i + k, 0);
            b[(size_t)k] = src ? src(t0 + i + k, 1) : gen.sample(t0 + i + k, 1);
        }
        proc.process(s, a.data(), b.data(), a.data(), b.data(), m);    // in place, like the MPC
        for (int k = 0; k < m; ++k) { L[(size_t)(i + k)] = a[(size_t)k]; R[(size_t)(i + k)] = b[(size_t)k]; }
    }
}

static bool sameBits(const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}
static bool finite(const std::vector<float>& v) { for (float x : v) if (!std::isfinite(x)) return false; return true; }
static float peak(const std::vector<float>& v) { float p = 0; for (float x : v) p = std::max(p, std::fabs(x)); return p; }
static double rms(const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0; for (size_t i = from; i < to && i < v.size(); ++i) s += (double)v[i] * v[i];
    return std::sqrt(s / (double)std::max<size_t>(1, to - from));
}
static double meanDiff(const std::vector<float>& a, const std::vector<float>& b)
{
    double d = 0; for (size_t i = 0; i < a.size(); ++i) d += std::fabs((double)a[i] - b[i]); return d / (double)a.size();
}
// Hann-windowed single-bin DFT amplitude
static double bin(const std::vector<float>& v, size_t from, size_t n, double hz)
{
    double re = 0, im = 0, ws = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(6.283185307179586 * (double)i / (double)(n - 1));
        re += w * v[from + i] * std::cos(6.283185307179586 * hz * (double)i / FS);
        im += w * v[from + i] * std::sin(6.283185307179586 * hz * (double)i / FS);
        ws += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / ws;
}

static double lvlOf(const std::vector<float>& v) { return rms(v, 0, v.size()); }

static Settings withBendKnobs(Settings s)
{
    s.bBias = 100; s.bRect = 100; s.bRing = 100; s.bRegen = 100; s.bBody = 100; s.bBloom = 100; s.bRail = hfet::kRailStarve;
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
static void testStockMatches110()
{
    struct Case { const char* name; Settings s; int block; };
    std::vector<Case> cases;
    Settings d;
    cases.push_back({"init", d, 128});
    { Settings s = d; s.quality = 0; cases.push_back({"eco", s, 128}); }
    { Settings s = d; s.routing = 1; s.drive2 = 85; s.drive3 = 80; s.level2 = 0; s.mix = 70; s.outputDb = -4; cases.push_back({"serial crushed", s, 32}); }
    { Settings s = d; s.mode = 1; s.chan2 = 1; s.chan3 = 2; s.focus2 = 1; s.focus3 = 3; s.shape2 = 50; s.shape3 = 10; cases.push_back({"m/s wide", s, 512}); }
    { Settings s = d; s.solo = hfet::kSoloDist; s.inputDb = 12; cases.push_back({"listen added", s, 96}); }
    { Settings s = d; s.solo = hfet::kSoloMid; s.focus2 = 2; s.focus3 = 2; cases.push_back({"listen mid", s, 192}); }
    { Settings s = d; s.solo = hfet::kSoloSide; s.mode = 1; cases.push_back({"listen side", s, 64}); }
    { Settings s = d; s.on2 = false; s.drive3 = 100; s.level3 = 12; s.shape3 = 100; s.inputDb = 24; cases.push_back({"3rd only hot", s, 128}); }
    { Settings s = d; s.on3 = false; s.drive2 = 100; s.level2 = 12; s.quality = 0; s.inputDb = -12; cases.push_back({"2nd only eco", s, 37}); }
    for (Case& c : cases)
    {
        for (int bent = 0; bent < 2; ++bent)
        {
            Settings mine = bent ? withBendKnobs(c.s) : c.s;     // Bend stays down
            auto ref = std::make_unique<ref110::TwinHarmonic110>();
            auto eng = std::make_unique<Engine>();
            ref->prepare(FS); ref->reset(c.s);
            eng->prepare(FS); eng->reset(mine);
            std::vector<float> rl, rr, el, er;
            render(*ref, c.s, rl, rr, 44100 * 2, c.block);
            render(*eng, mine, el, er, 44100 * 2, c.block);
            CHECK(sameBits(rl, el) && sameBits(rr, er), "stock '%s'%s differs from 1.1.0 (mean diff %.3g)", c.name,
                  bent ? " with bend knobs set" : "", meanDiff(rl, el));
        }
    }
    // parameters moving between blocks (the smoothers and the reconfigure path)
    {
        auto ref = std::make_unique<ref110::TwinHarmonic110>();
        auto eng = std::make_unique<Engine>();
        Settings s;
        ref->prepare(48000.0); ref->reset(s);
        eng->prepare(48000.0); eng->reset(withBendKnobs(s));
        Source g1, g2;
        bool same = true;
        std::vector<float> a(512), b(512), c(512), e(512);
        for (int blk = 0; blk < 600; ++blk)
        {
            const int m = 32 + (blk * 97) % 480;
            s.drive2 = (float)((blk * 7) % 101); s.level3 = -30.0f + (float)((blk * 13) % 43); s.shape2 = (float)((blk * 3) % 101);
            s.focus3 = (blk / 50) % 4; s.quality = (blk / 120) % 2; s.routing = (blk / 70) % 2; s.mix = (float)((blk * 11) % 101);
            s.on2 = (blk / 90) % 3 != 1; s.mode = (blk / 200) % 2;
            for (int k = 0; k < m; ++k) { a[(size_t)k] = c[(size_t)k] = g1.sample(blk * 512 + k, 0); b[(size_t)k] = e[(size_t)k] = g2.sample(blk * 512 + k, 1); }
            ref->process(s, a.data(), b.data(), a.data(), b.data(), m);
            eng->process(withBendKnobs(s), c.data(), e.data(), c.data(), e.data(), m);
            if (std::memcmp(a.data(), c.data(), (size_t)m * 4) != 0 || std::memcmp(b.data(), e.data(), (size_t)m * 4) != 0) same = false;
        }
        CHECK(same, "moving parameters: 1.2.0 (Bend down) differs from 1.1.0");
    }
    std::printf("  stock path = Twin Harmonic 1.1.0, bit for bit (%d settings x bend knobs at 0 / max, plus 600 moving blocks)\n",
                (int)cases.size());
}

// ---------------------------------------------------------------------------------------------------------------
static void testBendSafe()
{
    int combos = 0;
    float worst = 0.0f;
    for (int rail = 0; rail < 3; ++rail)
        for (int q = 0; q < 2; ++q)
            for (int routing = 0; routing < 2; ++routing)
                for (int mode = 0; mode < 2; ++mode)
                    for (int bloom = -1; bloom <= 1; bloom += 2)
                    {
                        Settings s = withBendKnobs(Settings());
                        s.bend = true; s.bRail = rail; s.quality = q; s.routing = routing; s.mode = mode; s.bBloom = 100.0f * (float)bloom;
                        s.inputDb = 24; s.drive2 = 100; s.drive3 = 100; s.level2 = 12; s.level3 = 12; s.outputDb = 0;
                        auto e = std::make_unique<Engine>();
                        e->prepare(FS); e->reset(s);
                        std::vector<float> L, R;
                        render(*e, s, L, R, 44100, 128);
                        // and silence afterwards: the squeal must stay bounded
                        std::vector<float> L2, R2;
                        render(*e, s, L2, R2, 22050, 128, [](long, int) { return 0.0f; });
                        const float pk = std::max(std::max(peak(L), peak(R)), std::max(peak(L2), peak(R2)));
                        // the same settings with Bend down: +24 dB in is already ~+24 dB out, so "bounded" is relative
                        Settings st = s; st.bend = false;
                        auto e0 = std::make_unique<Engine>();
                        e0->prepare(FS); e0->reset(st);
                        std::vector<float> S0, S1;
                        render(*e0, st, S0, S1, 44100, 128);
                        const float stockPk = std::max(peak(S0), peak(S1));
                        worst = std::max(worst, pk / stockPk);
                        CHECK(finite(L) && finite(R) && finite(L2) && finite(R2) && pk < 2.0f * stockPk,
                              "bent rail %d q %d routing %d mode %d bloom %d: finite %d peak %.2f (stock %.2f)", rail, q, routing,
                              mode, bloom, finite(L) && finite(R) && finite(L2) && finite(R2), pk, stockPk);
                        ++combos;
                    }
    std::printf("  %d bent combinations (every bend at max, +24 dB in) finite; loudest peak %.2fx the stock peak\n", combos, worst);
}

// Each bend alone against Bend up with every bend at zero (same settings otherwise).
static void testEachBend()
{
    Settings base;
    base.bend = true; base.drive2 = 60; base.drive3 = 55; base.level2 = -3; base.level3 = -6;
    auto run = [](const Settings& s, std::vector<float>& L, std::vector<float>& R, float (*src)(long, int) = nullptr) {
        auto e = std::make_unique<Engine>();
        e->prepare(FS); e->reset(s);
        render(*e, s, L, R, 44100, 128, src);
    };
    std::vector<float> rl, rr;
    run(base, rl, rr);
    struct B { const char* name; Settings s; };
    std::vector<B> bends;
    { Settings s = base; s.bBias = 100; bends.push_back({"Gate Bias", s}); }
    { Settings s = base; s.bRect = 100; bends.push_back({"Rectify", s}); }
    { Settings s = base; s.bRing = 100; bends.push_back({"Ring", s}); }
    { Settings s = base; s.bRegen = 100; bends.push_back({"Regen", s}); }
    { Settings s = base; s.bBody = 100; bends.push_back({"Body", s}); }
    { Settings s = base; s.bBloom = -100; bends.push_back({"Bloom thin", s}); }
    { Settings s = base; s.bBloom = 100; bends.push_back({"Bloom up", s}); }
    { Settings s = base; s.bRail = hfet::kRail9; bends.push_back({"Rail 9V", s}); }
    { Settings s = base; s.bRail = hfet::kRailStarve; bends.push_back({"Rail Starve", s}); }
    for (B& b : bends)
    {
        std::vector<float> L, R;
        run(b.s, L, R);
        const double d = meanDiff(L, rl), lvl = rms(rl, 0, rl.size());
        CHECK(d > 0.02 * lvl && finite(L), "%s does too little (mean diff %.5f vs level %.4f)", b.name, d, lvl);
        std::printf("  %-12s changes the output by %5.1f %% of its level\n", b.name, 100.0 * d / lvl);
    }
    // Bend up with every bend at zero is still the stock sound (the bent loop with nothing bent)
    {
        Settings off = base; off.bend = false;
        std::vector<float> L, R;
        run(off, L, R);
        CHECK(meanDiff(L, rl) < 1e-6 * lvlOf(rl), "Bend up with all bends at 0 strays from stock by %.3g", meanDiff(L, rl));
        std::printf("  Bend up, every bend at 0: within %.1f dB of stock (float rounding only)\n",
                    20.0 * std::log10(meanDiff(L, rl) / lvlOf(rl) + 1e-30));
    }

    // what each one is meant to do
    auto sine330 = [](long t, int) { return sineAt(t, 330.0f, 0.4f); };
    {   // Rectify: an octave up (660 Hz) appears in the added harmonics, more than without it
        Settings s = base; s.solo = hfet::kSoloDist; s.on3 = false;
        Settings r = s; r.bRect = 100;
        std::vector<float> a, ar, b2, br;
        run(s, a, ar, sine330); run(r, b2, br, sine330);
        // the stock 2ND already makes 660 Hz; Rectify feeds the octave into the generator, so 1320 Hz (its 2nd) rises
        const double o0 = bin(a, 22050, 8192, 1320.0), o1 = bin(b2, 22050, 8192, 1320.0);
        CHECK(o1 > 2.0 * o0, "Rectify: 1320 Hz %.4f -> %.4f", o0, o1);
    }
    {   // Regen at max: it keeps squealing after the input stops; at 0 the tail dies
        Settings s = base; s.bRegen = 100;
        auto e = std::make_unique<Engine>();
        e->prepare(FS); e->reset(s);
        std::vector<float> L, R, L2, R2;
        render(*e, s, L, R, 22050, 128);
        render(*e, s, L2, R2, 22050, 128, [](long, int) { return 0.0f; });
        const double tail = rms(L2, 11025, 22050);
        CHECK(tail > 0.01, "Regen: no squeal after the input stops (%.4f)", tail);
        std::printf("  Regen 100 %%: squeal after the input stops at %.1f dBFS rms\n", 20.0 * std::log10(tail + 1e-12));
    }
    {   // Body: hum with no input at all
        Settings s = base; s.bBody = 100;
        std::vector<float> L, R;
        run(s, L, R, [](long, int) { return 0.0f; });
        const double h = rms(L, 4410, 44100);
        CHECK(h > 1e-4 && h < 0.2, "Body: hum level %.5f", h);
        CHECK(bin(L, 4410, 16384, 50.0) > 1e-4, "Body: no 50 Hz");
    }
    {   // Gate Bias: a decaying note is cut off early (gated), and sputters on the way
        auto decay = [](long t, int) { return sineAt(t, 220.0f, 0.6f) * (float)std::exp(-(double)t / 12000.0); };
        Settings s = base; Settings g = base; g.bBias = 100;
        std::vector<float> a, ar, b2, br;
        run(s, a, ar, decay); run(g, b2, br, decay);
        const double late0 = rms(a, 30000, 40000), late1 = rms(b2, 30000, 40000);
        CHECK(late1 < 0.5 * late0, "Gate Bias: the decay is not gated (%.4f vs %.4f)", late1, late0);
    }
    {   // Rail Starve squashes peaks harder than 9 V, which squashes harder than 18 V
        Settings s = base; s.inputDb = 12;
        Settings r9 = s; r9.bRail = hfet::kRail9;
        Settings rs = s; rs.bRail = hfet::kRailStarve;
        std::vector<float> a, ar, b2, br, c, cr;
        run(s, a, ar); run(r9, b2, br); run(rs, c, cr);
        CHECK(peak(b2) < peak(a) && peak(c) < peak(b2), "Rail peaks 18V %.2f 9V %.2f Starve %.2f", peak(a), peak(b2), peak(c));
    }
}

static void testBendGlidesOut()
{
    Settings s = withBendKnobs(Settings());
    s.bend = true;
    auto e = std::make_unique<Engine>();
    e->prepare(FS); e->reset(s);
    std::vector<float> L, R;
    render(*e, s, L, R, 22050, 128);
    CHECK(e->bentActive(), "Bend up but the bent loop is not running");
    s.bend = false;
    render(*e, s, L, R, 44100, 128);
    CHECK(!e->bentActive(), "Bend down, but the bent loop is still running after 1 s");
    CHECK(finite(L), "glide out not finite");
    // switching Bend never jumps: the largest sample-to-sample step stays musical
    Settings t; t.bBias = 60; t.bRing = 50;
    auto e2 = std::make_unique<Engine>();
    e2->prepare(FS); e2->reset(t);
    std::vector<float> A, B, C, D;
    render(*e2, t, A, B, 11025, 128, [](long q, int) { return sineAt(q, 100.0f, 0.3f); });
    t.bend = true;
    render(*e2, t, C, D, 11025, 128, [](long q, int) { return sineAt(q + 11025, 100.0f, 0.3f); });
    float jump = 0;
    for (size_t i = 1; i < 512; ++i) jump = std::max(jump, std::fabs(C[i] - C[i - 1]));
    CHECK(jump < 0.2f, "Bend switching on jumps by %.3f", jump);
}

// ---------------------------------------------------------------------------------------------------------------
static void testHardening()
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (int bent = 0; bent < 2; ++bent)
    {
        Settings s; s.bend = bent != 0; if (bent) s = withBendKnobs(s), s.bend = true;
        auto e = std::make_unique<Engine>();
        e->prepare(FS); e->reset(s);
        std::vector<float> a(128), b(128);
        bool ok = true;
        for (int blk = 0; blk < 400; ++blk)
        {
            for (int k = 0; k < 128; ++k)
            {
                float v = sineAt(blk * 128 + k, 440.0f, 0.5f);
                if (blk == 10 && k == 5) v = nan;
                if (blk == 20 && k == 9) v = inf;
                if (blk == 30) v = (k & 1) ? 1e30f : -1e30f;
                if (blk == 40 && k == 0) v = -inf;
                a[(size_t)k] = v; b[(size_t)k] = (k == 3 && blk == 50) ? nan : v;
            }
            e->process(s, a.data(), b.data(), a.data(), b.data(), 128);
            for (int k = 0; k < 128; ++k) ok = ok && std::isfinite(a[(size_t)k]) && std::isfinite(b[(size_t)k]);
        }
        CHECK(ok, "garbage input (bent %d): non-finite output", bent);
        // after the garbage, the stock path sounds like a fresh engine again (the filters healed / never broke)
        std::vector<float> L, R;
        render(*e, s, L, R, 8192, 128, [](long t, int) { return sineAt(t, 440.0f, 0.5f); });
        CHECK(rms(L, 4096, 8192) > 0.1, "no sound after garbage input (bent %d)", bent);
    }
    // odd rates and blocks
    const double rates[] = {8000.0, 22050.0, 48000.0, 96000.0, 192000.0, 0.0, -5.0, 1e9};
    for (double r : rates)
    {
        Settings s = withBendKnobs(Settings()); s.bend = true;
        auto e = std::make_unique<Engine>();
        e->prepare(r); e->reset(s);
        std::vector<float> L, R;
        render(*e, s, L, R, 20000, 7);
        CHECK(finite(L) && finite(R) && peak(L) < 12.0f, "rate %g: finite %d peak %.2f", r, finite(L), peak(L));
    }
    // NaN settings reach the engine only if the plugin's sanitiser is bypassed: still finite
    {
        Settings s; s.drive2 = nan; s.level3 = inf; s.mix = nan; s.bBloom = nan; s.bend = true; s.bRegen = nan;
        auto e = std::make_unique<Engine>();
        e->prepare(FS); e->reset(s);
        std::vector<float> L, R;
        render(*e, s, L, R, 8192, 128);
        CHECK(finite(L) && finite(R), "NaN settings: non-finite output");
    }
}

// ---------------------------------------------------------------------------------------------------------------
static void testHarmonics()
{
    for (int kind = 0; kind < 2; ++kind)
    {
        Settings s; s.solo = hfet::kSoloDist; s.on2 = kind == 0; s.on3 = kind == 1; s.shape2 = 0; s.shape3 = 0;
        s.drive2 = 50; s.drive3 = 50; s.level2 = 0; s.level3 = 0;
        auto e = std::make_unique<Engine>();
        e->prepare(FS); e->reset(s);
        std::vector<float> L, R;
        render(*e, s, L, R, 44100, 128, [](long t, int) { return sineAt(t, 1000.0f, 0.25f); });
        const double h1 = bin(L, 22050, 16384, 1000.0), h2 = bin(L, 22050, 16384, 2000.0), h3 = bin(L, 22050, 16384, 3000.0);
        if (kind == 0) CHECK(h2 > 30.0 * h3 && h2 > 30.0 * h1, "2ND not even: H1 %.5f H2 %.5f H3 %.5f", h1, h2, h3);
        else           CHECK(h3 > 30.0 * h2 && h3 > 10.0 * h1, "3RD not odd: H1 %.5f H2 %.5f H3 %.5f", h1, h2, h3);
    }
}

static void testCpu()
{
#if defined(__SANITIZE_ADDRESS__) || defined(HFET_SANITIZE)
    return;
#endif
    struct C { const char* name; Settings s; };
    Settings hq; Settings eco; eco.quality = 0;
    Settings bent = withBendKnobs(Settings()); bent.bend = true; bent.bRail = hfet::kRailStarve;
    const C cases[] = {{"stock HQ", hq}, {"stock Eco", eco}, {"all bends HQ", bent}};
    for (const C& c : cases)
    {
        auto e = std::make_unique<Engine>();
        e->prepare(FS); e->reset(c.s);
        std::vector<float> a(128), b(128);
        Source g;
        const int blocks = 6000;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < blocks; ++i)
        {
            for (int k = 0; k < 128; ++k) { a[(size_t)k] = g.sample(i * 128 + k, 0); b[(size_t)k] = a[(size_t)k]; }
            e->process(c.s, a.data(), b.data(), a.data(), b.data(), 128);
        }
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double load = sec / (blocks * 128 / FS) * 100.0;
        std::printf("  CPU %-13s %.2f %% of one core of this computer (test signal included)\n", c.name, load);
        CHECK(load < 5.0, "%s too slow: %.2f %%", c.name, load);
    }
}

int main()
{
    testStockMatches110();
    testBendSafe();
    testEachBend();
    testBendGlidesOut();
    testHardening();
    testHarmonics();
    testCpu();
    if (fails) { std::printf("dsp_test: %d FAILED\n", fails); return 1; }
    std::printf("dsp_test: all passed\n");
    return 0;
}
