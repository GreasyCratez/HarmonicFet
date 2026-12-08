// End-to-end check of the REAL plugin library, driven through the VST2 interface the way the MPC drives it.
//
// 1.2.0 is about not crashing the MPC, so most of this checks behaviour around the host:
//   * identity (uid Gf9X, 27 parameters, 13 programs, a real tail), and the plugin never calls the host
//     (no audioMasterAutomate, no MIDI out) and starts no threads of its own,
//   * Bend down through the real plugin: the bend knobs change nothing, bit for bit,
//   * NaN / out-of-range parameter writes and a project chunk round trip,
//   * stress: audio on one thread (block sizes 1..512) while another thread suspends/resumes, changes the sample
//     rate and block size, writes random (and NaN) parameters, switches programs and saves/loads state: the
//     overlaps the MPC host contract allows. Output must stay finite and bounded.
//
// tools/check_sanitizers.sh builds the plugin and this test with ASan/UBSan and, separately, TSan, and runs both:
//   clang++ -std=c++17 -O1 -g -fsanitize=address,undefined -I<sdk>/framework tests/plugin_e2e.cpp -o e2e && ./e2e <dylib>
#include "mpc_vst2_abi.h"

#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <dirent.h>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <thread>
#include <vector>

// The plugin's parameter indices (src/HarmonicFet.cpp; permanent).
enum
{
    kOutput = 0, kInput, kMix, k2On, k2Drive, k2Level, k2Shape, k2Focus, k2Chan,
    k3On, k3Drive, k3Level, k3Shape, k3Focus, k3Chan, kRouting, kMode, kSolo, kQuality,
    kBBias, kBRect, kBRing, kBRegen, kBBody, kBBloom, kBRail, kBBend, kNumParams
};

static std::atomic<int> hostAutomate{0}, hostMidiOut{0}, hostOther{0};
static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    if (op == audioMasterAutomate) ++hostAutomate;
    else if (op == audioMasterProcessEvents) ++hostMidiOut;
    else if (op != audioMasterVersion && op != audioMasterGetTime) ++hostOther;
    return op == audioMasterVersion ? 2400 : 0;
}

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

// Threads in this process (-1 where the platform has no cheap way to ask).
static int threadCount()
{
#if defined(__APPLE__)
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &list, &n) != KERN_SUCCESS) return -1;
    for (mach_msg_type_number_t i = 0; i < n; ++i) mach_port_deallocate(mach_task_self(), list[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)list, sizeof(thread_t) * n);
    return (int)n;
#elif defined(__linux__)
    int n = 0;
    if (DIR* d = opendir("/proc/self/task")) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') ++n; closedir(d); }
    return n;
#else
    return -1;
#endif
}

static float testSignal(long t, int ch)
{
    const float a = 0.3f * std::sin(0.031f * (float)t) + 0.2f * std::sin((ch ? 0.0071f : 0.0069f) * (float)t);
    return ((t / 4410) % 3 == 0) ? a : 0.6f * a;
}

struct Inst
{
    AEffect* e = nullptr;
    std::vector<float> L = std::vector<float>(512), R = std::vector<float>(512);
    long t = 0;
    explicit Inst(void* h, float rate = 44100.0f)
    {
        e = ((AEffect * (*)(audioMasterCallback)) dlsym(h, "VSTPluginMain"))(host);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, rate);
        e->dispatcher(e, effSetBlockSize, 0, 512, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
        e->dispatcher(e, effStartProcess, 0, 0, nullptr, 0);
    }
    ~Inst()
    {
        e->dispatcher(e, effStopProcess, 0, 0, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0);
        e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    }
    Inst(const Inst&) = delete;
    Inst& operator=(const Inst&) = delete;

    // n frames in place (like the MPC); returns false on non-finite or absurd output
    bool block(int n = 128, std::vector<float>* keepL = nullptr)
    {
        for (int i = 0; i < n; ++i) { L[(size_t)i] = testSignal(t + i, 0); R[(size_t)i] = testSignal(t + i, 1); }
        t += n;
        float* io[2] = {L.data(), R.data()};
        e->processReplacing(e, io, io, n);
        bool ok = true;
        for (int i = 0; i < n; ++i)
            ok = ok && std::isfinite(L[(size_t)i]) && std::isfinite(R[(size_t)i]) && std::fabs(L[(size_t)i]) < 64.0f &&
                 std::fabs(R[(size_t)i]) < 64.0f;
        if (keepL) keepL->insert(keepL->end(), L.begin(), L.begin() + n);
        return ok;
    }
    bool blocks(int count, int n = 128) { bool ok = true; for (int b = 0; b < count; ++b) ok = block(n) && ok; return ok; }
    void set(int i, float norm) { e->setParameter(e, i, norm); }
    float get(int i) { return e->getParameter(e, i); }
    std::vector<char> chunk()
    {
        void* data = nullptr;
        const VstIntPtr n = e->dispatcher(e, effGetChunk, 0, 0, &data, 0);
        return n > 0 && data ? std::vector<char>((char*)data, (char*)data + n) : std::vector<char>();
    }
    bool load(std::vector<char>& c) { return e->dispatcher(e, effSetChunk, 0, (VstIntPtr)c.size(), c.data(), 0) == 1; }
    std::string text(VstInt32 op, int index)
    {
        char buf[256] = {0};
        e->dispatcher(e, op, index, 0, buf, 0);
        return buf;
    }
};

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: plugin_e2e <harmonicfet.dylib|.so>\n"); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::printf("dlopen: %s\n", dlerror()); return 2; }

    const int threadsBefore = threadCount();
    {
        Inst a(h);
        CHECK(a.e->numParams == kNumParams, "numParams %d", (int)a.e->numParams);
        CHECK(a.e->uniqueID == MPC_FOURCC('G', 'f', '9', 'X'), "uid changed: 0x%08x", (unsigned)a.e->uniqueID);
        CHECK(a.e->numPrograms == 13, "numPrograms %d", (int)a.e->numPrograms);
        CHECK(a.e->dispatcher(a.e, effGetTailSize, 0, 0, nullptr, 0) == 6144, "tail %ld",
              (long)a.e->dispatcher(a.e, effGetTailSize, 0, 0, nullptr, 0));
        CHECK(a.e->dispatcher(a.e, effGetVendorVersion, 0, 0, nullptr, 0) == 1200, "version");
        CHECK(a.text(effGetEffectName, 0) == "HarmonicFet", "name '%s'", a.text(effGetEffectName, 0).c_str());
        CHECK(a.e->dispatcher(a.e, effCanDo, 0, 0, (void*)"receiveVstMidiEvent", 0) != 1, "asks for MIDI");
        CHECK(a.blocks(40), "non-finite output at the defaults");
        CHECK(threadsBefore < 0 || threadCount() == threadsBefore, "the plugin started %d thread(s)", threadCount() - threadsBefore);

        // parameter ids, names, display text (formatValue on the UI thread)
        CHECK(a.text(effGetParamName, kBBend) == "Bend", "param 26 name '%s'", a.text(effGetParamName, kBBend).c_str());
        a.set(kBBloom, 0.5f);
        CHECK(a.text(effGetParamDisplay, kBBloom) == "Stock", "bloom display '%s'", a.text(effGetParamDisplay, kBBloom).c_str());
        a.set(kBBloom, 0.0f);
        CHECK(a.text(effGetParamDisplay, kBBloom) == "Thin 100", "bloom display '%s'", a.text(effGetParamDisplay, kBBloom).c_str());
        a.set(kBBloom, 0.5f);
        for (int i = 0; i < kNumParams; ++i) CHECK(!a.text(effGetParamDisplay, i).empty(), "param %d has no display text", i);

        // programs: 0-7 the 1.1.0 ones, 8-12 "Bent: ..." with Bend up
        for (int p = 0; p < 13; ++p)
        {
            a.e->dispatcher(a.e, effSetProgram, 0, p, nullptr, 0);
            const std::string name = a.text(effGetProgramName, 0);
            const bool bent = name.rfind("Bent: ", 0) == 0;
            CHECK(bent == (p >= 8), "program %d '%s'", p, name.c_str());
            CHECK((a.get(kBBend) >= 0.5f) == bent, "program %d Bend %.1f", p, (double)a.get(kBBend));
            CHECK(a.blocks(60), "program %d '%s': non-finite output", p, name.c_str());
        }
        a.e->dispatcher(a.e, effSetProgram, 0, 0, nullptr, 0);
    }

    // Bend down: the bend knobs do nothing at all (bit for bit through the real plugin); Bend up: they do.
    {
        Inst plain(h), knobs(h), bent(h);
        for (int i = kBBias; i <= kBBody; ++i) knobs.set(i, 1.0f), bent.set(i, 1.0f);
        knobs.set(kBBloom, 1.0f); knobs.set(kBRail, 1.0f);
        bent.set(kBBloom, 1.0f); bent.set(kBRail, 1.0f); bent.set(kBBend, 1.0f);
        for (Inst* x : {&plain, &knobs, &bent}) x->set(k2Drive, 0.7f), x->set(k3Drive, 0.6f);
        std::vector<float> p, k, b;
        for (int i = 0; i < 300; ++i) { plain.block(128, &p); knobs.block(128, &k); bent.block(128, &b); }
        CHECK(p.size() == k.size() && std::memcmp(p.data(), k.data(), p.size() * sizeof(float)) == 0,
              "Bend down: the bend knobs changed the output");
        double d = 0; for (size_t i = 0; i < p.size(); ++i) d += std::fabs((double)p[i] - b[i]);
        CHECK(d / (double)p.size() > 1e-3, "Bend up: the bends changed nothing (%.3g)", d / (double)p.size());
    }

    // garbage parameter values, then a chunk round trip
    {
        Inst a(h);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        a.set(k2Drive, nan); a.set(kOutput, nan); a.set(kBBloom, nan); a.set(kMix, 7.0f); a.set(kInput, -3.0f);
        a.set(kBBend, 1.0f); a.set(kBRegen, nan);
        CHECK(a.blocks(100), "NaN / out-of-range parameters: non-finite output");
        a.set(k2Drive, 0.5f); a.set(kOutput, 0.66f); a.set(kBBloom, 0.5f); a.set(kMix, 1.0f); a.set(kInput, 0.33f);
        a.set(kBRegen, 0.0f); a.set(kBBend, 0.0f);
        std::vector<float> out;
        for (int i = 0; i < 100; ++i) a.block(128, &out);
        double e = 0; for (size_t i = out.size() / 2; i < out.size(); ++i) e += (double)out[i] * out[i];
        CHECK(e > 1.0, "no sound after NaN parameters were replaced (%.3g)", e);

        std::mt19937 rng(3);
        for (int i = 0; i < kNumParams; ++i) a.set(i, (float)(rng() % 1000) / 999.0f);
        a.blocks(4);
        std::vector<char> c = a.chunk();
        CHECK(!c.empty(), "empty chunk");
        Inst b(h);
        CHECK(b.load(c), "chunk not accepted");
        b.blocks(2);
        std::vector<char> c2 = b.chunk();
        CHECK(c == c2, "chunk round trip differs (%zu vs %zu bytes)", c.size(), c2.size());
        for (int i = 0; i < kNumParams; ++i) CHECK(std::fabs(a.get(i) - b.get(i)) < 1e-6f, "param %d lost in the chunk", i);
        std::vector<char> junk(37, (char)0x5A);
        b.load(junk);
        CHECK(b.blocks(10), "non-finite after a junk chunk");
    }

    // --- stress: the overlaps the MPC allows (UI thread vs audio thread) ---
    int stressOps = 0;
    long stressBlocks = 0;
    {
        Inst a(h);
        a.set(kBBend, 1.0f); a.set(kBRegen, 0.6f); a.set(kBBias, 0.5f);
        std::atomic<bool> stop{false}, bad{false};
        std::atomic<long> nblocks{0};
        std::thread audio([&] {
            std::mt19937 r2(11);
            while (!stop.load())
            {
                const int n = (r2() % 4 == 0) ? 1 + (int)(r2() % 31) : 32 + (int)(r2() % 481);
                if (!a.block(n)) bad.store(true);
                ++nblocks;
            }
        });
        std::mt19937 rng(7);
        std::vector<char> c = a.chunk();
        const float rates[] = {22050.0f, 44100.0f, 48000.0f, 88200.0f, 96000.0f, 192000.0f};
        const int sizes[] = {32, 64, 128, 256, 512};
        auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4))
        {
            const int op = (int)(rng() % 10);
            if (op == 0) { a.e->dispatcher(a.e, effMainsChanged, 0, 0, nullptr, 0); a.e->dispatcher(a.e, effMainsChanged, 0, 1, nullptr, 0); }
            else if (op == 1) a.e->dispatcher(a.e, effSetSampleRate, 0, 0, nullptr, rates[rng() % 6]);
            else if (op == 2) a.e->dispatcher(a.e, effSetBlockSize, 0, sizes[rng() % 5], nullptr, 0);
            else if (op == 3) c = a.chunk();
            else if (op == 4) a.load(c);
            else if (op == 5) a.e->dispatcher(a.e, effSetProgram, 0, (VstIntPtr)(rng() % 13), nullptr, 0);
            else if (op == 6) a.set((int)(rng() % kNumParams), (rng() % 50 == 0) ? std::numeric_limits<float>::quiet_NaN()
                                                                                  : (float)(rng() % 1000) / 999.0f);
            else if (op == 7) { char buf[64]; a.e->dispatcher(a.e, effGetParamDisplay, (VstInt32)(rng() % kNumParams), 0, buf, 0); }
            else a.set((int)(rng() % kNumParams), (float)(rng() % 1000) / 999.0f);
            ++stressOps;
        }
        stop.store(true);
        audio.join();
        stressBlocks = nblocks.load();
        CHECK(!bad.load(), "non-finite or absurd output under the stress test");
        CHECK(stressBlocks > 100, "the audio thread hardly ran (%ld blocks)", stressBlocks);
        // and it still works normally afterwards
        a.e->dispatcher(a.e, effSetSampleRate, 0, 0, nullptr, 44100.0f);
        a.e->dispatcher(a.e, effMainsChanged, 0, 0, nullptr, 0);
        a.e->dispatcher(a.e, effMainsChanged, 0, 1, nullptr, 0);
        a.e->dispatcher(a.e, effSetProgram, 0, 0, nullptr, 0);
        std::vector<float> out;
        for (int i = 0; i < 100; ++i) a.block(128, &out);
        double e = 0; for (size_t i = out.size() / 2; i < out.size(); ++i) e += (double)out[i] * out[i];
        CHECK(e > 1.0, "no sound after the stress test (%.3g)", e);
        std::printf("  stress: %d UI-thread operations against %ld audio blocks (1..512 frames), output finite\n",
                    stressOps, stressBlocks);
    }

    CHECK(hostAutomate.load() == 0, "the plugin called audioMasterAutomate %d times", hostAutomate.load());
    CHECK(hostMidiOut.load() == 0, "the plugin sent MIDI %d times", hostMidiOut.load());
    CHECK(hostOther.load() == 0, "the plugin made %d other host calls", hostOther.load());
    if (fails) { std::printf("plugin_e2e: %d FAILED\n", fails); return 1; }
    std::printf("plugin_e2e: all passed (identity, no host calls, no threads, Bend down = stock, NaN params, chunk, stress)\n");
    return 0;
}
