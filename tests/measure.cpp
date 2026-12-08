// measure.cpp - bench test for hfet_engine.h: harmonic spectrum of each generator and
// the oversampler's response. SPDX-License-Identifier: MIT
//   c++ -std=c++17 -O2 -I framework -I plugins/HarmonicFet/src plugins/HarmonicFet/tests/measure.cpp -o /tmp/measure && /tmp/measure
#include "hfet_engine.h"
#include <cstdio>
#include <vector>
using namespace hfet;

static double bin(const std::vector<float>& v, double hz, double sr)
{   // Hann-windowed single-bin DFT, returns amplitude
    double re = 0, im = 0, wsum = 0; const size_t n = v.size();
    for (size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(6.283185307179586 * i / (n - 1));
        re += w * v[i] * std::cos(6.283185307179586 * hz * i / sr);
        im += w * v[i] * std::sin(6.283185307179586 * hz * i / sr);
        wsum += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / wsum;
}
static double db(double a) { return 20.0 * std::log10(a + 1e-12); }

int main()
{
    static const CurveTable table;
    const double sr = 44100.0, f = 1000.0;
    std::printf("== oversampler: up -> down, level of a sine (dB) ==\n");
    for (double hz : {100.0, 1000.0, 10000.0, 18000.0, 20000.0, 21000.0}) {
        Halfband up, down; std::vector<float> out;
        for (int i = 0; i < 44100; ++i) { float a, b; up.up((float)std::sin(6.283185307179586 * hz * i / sr), a, b); float y = down.down(a, b); if (i > 8000) out.push_back(y); }
        std::printf("  %7.0f Hz: %6.2f\n", hz, db(bin(out, hz, sr)));
    }
    std::printf("== oversampler: image rejection (sine at f, measured at 2x rate at fs - f) ==\n");
    for (double hz : {1000.0, 10000.0, 18000.0, 20000.0}) {
        Halfband up; std::vector<float> out;
        for (int i = 0; i < 44100; ++i) { float a, b; up.up((float)std::sin(6.283185307179586 * hz * i / sr), a, b); if (i > 8000) { out.push_back(a); out.push_back(b); } }
        std::printf("  %7.0f Hz: pass %6.2f  image %7.2f\n", hz, db(bin(out, hz, 2 * sr)), db(bin(out, sr - hz, 2 * sr)));
    }
    for (int kind = 0; kind < 2; ++kind) {
        std::printf("== %s generator, 1 kHz sine, 2x oversampled: harmonics in dB re input ==\n", kind == 0 ? "EVEN" : "ODD");
        std::printf("  in dBFS  drive dB |   H1     H2     H3     H4     H5     H6     H7 |  DC\n");
        for (double inDb : {-18.0, -6.0}) for (double drvDb : {-12.0, 0.0, 12.0, 24.0, 36.0}) {
            const float amp = (float)std::pow(10.0, inDb / 20.0), drive = (float)std::pow(10.0, drvDb / 20.0);
            GeneratorSetup s; s.configure(2 * sr, kFocusFull, 0.0f);
            Generator g; Halfband up, down; std::vector<float> out;
            for (int i = 0; i < 44100; ++i) {
                float a, b; up.up(amp * (float)std::sin(6.283185307179586 * f * i / sr), a, b);
                a = g.process(a, drive, s, kind == 0 ? Kind::Even : Kind::Odd, table);
                b = g.process(b, drive, s, kind == 0 ? Kind::Even : Kind::Odd, table);
                float y = down.down(a, b); if (i > 12000) out.push_back(y);
            }
            std::printf("  %6.0f   %6.0f   |", inDb, drvDb);
            for (int h = 1; h <= 7; ++h) std::printf(" %6.1f", db(bin(out, f * h, sr) / amp));
            double mean = 0; for (float v : out) mean += v; mean /= out.size();
            std::printf(" | %6.1f\n", db(std::fabs(mean) / amp));
        }
    }
    return 0;
}
