# HarmonicFet design notes

HarmonicFet is Twin Harmonic 1.1.0 renamed and reworked (1.2.0, 2026-12-05). Same uid (`Gf9X`), same 19 parameters
in the same order with the same ids, ranges and defaults, same eight programs. New: crash hardening, a hand-drawn
skin modelled on the Vertigo Sound VSM-3 hardware, and a BENT page (8 parameters appended, 5 programs appended).

Sources for the look: the VSM-3 user manual's front-panel images (vendor PDF), and photos of the hardware unit.
Nothing was copied: all art is drawn in code.

## Files

* `src/hfet_engine.h` the DSP (no framework, so the tests run it directly): generators, oversampler, bends.
* `src/HarmonicFet.cpp` parameters, programs, the per-block settings snapshot, the deferred prepare/reset.
* `tools/make_skin.py` the whole skin (MAIN drawn here, BENT through `tools/bent_board.py` + `tools/bent_spec.py`)
  and the previews in `docs/skin-preview/`.
* `tools/bent_board.py` an unmodified copy of MoodRing's master. `tools/bent_spec.py` this board's parts, plus the
  gold solder mask and the tuning-fork mascot, added to `bent_board` at import time.
* `tests/dsp_test.cpp` (run by `tools/build_all.py`), `tests/plugin_e2e.cpp` (run by `tools/check_sanitizers.sh`),
  `tests/measure.cpp` (bench measurements), `tests/ref_1_1_0/` a frozen copy of the 1.1.0 engine for the bit-identity
  tests.

## Engine (unchanged from 1.1.0)

Two generators make distortion products that are mixed under the untouched dry signal.

* **2ND (FET):** `e(u) = u^2 / (1 + |u|)`: a square law at low drive (pure 2nd harmonic), towards a full-wave
  rectifier (octave "crush") when pushed. Even harmonics only.
* **3RD (zener):** a cubic soft clip, flat above |u| = 1.5: pure 3rd at low drive, a symmetric hard clip when pushed.
  Odd harmonics only.
* A plain waveshaper also shifts DC (even) or changes the fundamental (odd). For a sine of amplitude A both are known
  (the "describing function"), so a peak follower measures A and the generator subtracts D(A) or N(A)·u. What is left
  is harmonics. The two curves are tabulated (257 points, indexed by A / (1 + A)).
* Per channel (L / R or Mid / Side): Input gain, then two branches: dry (never filtered, delayed or oversampled), and
  [2x up] → Focus band (Full, Low < 250 Hz, Mid 250 Hz-3 kHz, High > 3 kHz) → Drive → generator → Shape (two one-poles,
  20 kHz → 700 Hz) → Level. Serial: the 3RD hears what the 2ND added. Then [2x down] → 10 Hz DC blocker → × Mix
  → + dry → [M/S decode] → Listen To → Output.
* The 2x oversampler is a polyphase IIR half-band pair (musicdsp.org's public-domain 8th-order steep set). Eco skips
  it. Zero latency.

The stock path is the 1.1.0 arithmetic, expression for expression. `tests/dsp_test.cpp` compares it bit for bit
(`memcmp`) with the frozen 1.1.0 engine in `tests/ref_1_1_0/`: nine settings (Init, both paths, M/S, solos, Eco,
every Focus, extremes) with the bend knobs at 0 and at maximum while Bend is down, plus 600 blocks of moving
parameters.

## BENT page (1.2.0)

The board is the harmonic generator itself: Q1 (the JFET that makes the 2nd), the zener pair D3/D4 (the 3rd), U1
(the mix amp), C3 (the coupling cap) and the 18 V supply. Each bend is a mod you could solder onto that board.

| Bend | The mod | What you hear |
|---|---|---|
| Gate Bias | a pot that drags Q1's gate bias towards pinch-off | The 2ND's operating point slides with the signal, the negative half is starved, and a gate shuts below a threshold and sputters near it: gated, sputtering dying-battery fuzz. |
| Rectify | a full-wave bridge in front of the generators | The octave above the input (|x| minus its DC), then the generators' harmonics of that: octave fuzz. |
| Ring | a jumper from Q1's drain to the zener pair | The 2ND output ring-modulates the 3RD output: sum and difference tones, bell-like and inharmonic on chords. |
| Regen | U1's output back into Q1's input through a coupling cap | A resonant (900 Hz-3.5 kHz, follows the knob) feedback loop that squeals and keeps ringing after the input stops; soft-saturated so it stays bounded. |
| Body | a finger on Q1's gate | 50 Hz buzzy mains hum, hiss, random crackles, and a slow random wobble of the drive (×0.15 to ×1.85 at 100 %). |
| Bloom | the coupling cap swapped | Down ("Thin"): a smaller cap, the whole path high-passed towards 700 Hz. Up ("Bloom"): a bigger cap, lows below 150 Hz pushed into the generators, and the cap's charge chokes loud notes that then swell back. |
| Rail | the supply: 18V / 9V / Starve | 18V is stock headroom. 9V clips the generators asymmetrically (lower ceilings, positive side first) and the output softly. Starve sags under load, recovers slowly and sputters. |
| Bend | the master switch | Down: the stock plugin, bit for bit. Up: the bends act. |

Rules met: Bend (bool, default Off) is the master; every bend defaults to 0. While Bend is down the engine runs
`runBlock<false>`, the 1.1.0 loop, so the output is bit-identical to the stock plugin (DSP test, and again through the
plugin in `plugin_e2e`). After Bend goes down, the bent loop runs until every bend has glided to exactly zero (no
click), then hands back. With Bend up and every bend at 0 the output is within -139.9 dB of stock (float rounding).
Expensive maths (filter coefficients, the hum oscillator, random targets) runs at control rate (every 32 samples);
the randomness comes from the bends' own xorshift generator, never `rand()`. 48 combinations (every bend at max,
+24 dB in) stay finite, the loudest peak 0.51x the stock peak.

## Threads

Everything in `hfet::Engine` runs on the audio thread. `process()` reads one settings snapshot per block (non-finite
values fall back to the parameter's default), applies any pending prepare/reset, and runs the engine. `prepare()` and
`reset()` only store a sample rate (`std::atomic<float>`) and a flag (`std::atomic<bool>`). State load is already
deferred to the audio thread by the framework (`stateLoadPending_` → `reset()` → our flag). No threads, no host
calls, no I/O, no logging, no allocation after the constructor.

## Crash hardening (1.2.0)

Reported: Twin Harmonic "keeps crashing" on the user's MPC Key 61 (32-bit ARM, MPC OS 3.10.1.12). No device log
exists. 1.1.0 passes host_sim on this Mac.

**Proven on this Mac (not on the MPC).** `tests/plugin_e2e.cpp` loads the real library and runs audio on one thread
while a second thread does what the MPC's UI thread does (per the SDK's `docs/host-contract.md`): suspend/resume,
sample-rate and block-size changes, random parameter writes, program changes, state save/load.

* 1.1.0 under ThreadSanitizer: **69 reports, 59 of them in the plugin's DSP state**: `TwinHarmonic::prepare()` and
  `reset()` on the UI thread rewriting smoothers (33), biquads (16), DC blockers (6) and the oversamplers while
  `process()` was using them (4 more in `TwinHarmonic::prepare()` itself). The other 10 are in the SDK framework.
* 1.1.0 goes **permanently silent** after one NaN parameter write: the NaN reaches a smoother, then the filters,
  and nothing ever clears it. Not a crash, but it shows that bad state never healed.
* 1.1.0 reports `tailSamples = 1`.
* 1.1.0's describing-function lookup did not catch NaN: `(int)NaN` is undefined behaviour (on x86 it becomes
  INT_MIN and reads far outside the table; on ARM the conversion saturates to 0, so probably harmless there, but
  still undefined). Its table was a function-local static, built on the first `process()` call: about 130,000
  `sin()` calls on the audio thread at the first block.

**What 1.2.0 does.**

1. `prepare()`/`reset()` only set two atomics; `process()` applies them at the start of the next block. The
   framework's lazy `prepare()` on the audio thread therefore also only sets the atomics.
2. No allocation after the constructor. The engine has no heap buffers at all (fixed-size arrays only); the curve
   table is built per engine in the constructor.
3. `tailSamples = 6144`: the 10 Hz DC blocker on the harmonics decays 60 dB in about 4,850 samples at 44.1 kHz.
4. No host calls, no threads, no I/O in `process()` (the e2e test counts host callbacks and threads: zero
   automate/MIDI calls, no new thread).
5. Every non-finite or out-of-range value is caught where it enters: parameters (non-finite → default), input samples
   (clamped to ±64, NaN → 0), sample rate (outside 8-768 kHz → 44.1 kHz), choice indices (clamped), the table index
   (NaN-safe), shape amount (clamped). After each block `selfHeal()` checks each filter, generator, smoother and the
   bend state and clears only the piece that went non-finite (a few floats, never a big clear).

**Result.** 1.2.0 under ThreadSanitizer: 0 reports in plugin code; the rest (10-13 per run, depending on timing) are
the SDK framework's own (see below). Under ASan/UBSan: clean through about 3 million UI-thread operations against 73,000+ audio blocks per run.
NaN/inf/1e30 inputs, sample rates 0, -5 and 1e9, and NaN parameters all leave the output finite, and sound comes back.

**Hypothesis (not proven).** The Key 61 crashes come from the UI-thread `prepare()`/`reset()` racing `process()`: a
torn or half-reset filter state can go non-finite, and a host that treats a 1-sample tail as "no tail" may
suspend/resume often, which is exactly when that race runs. Nothing here reproduces a crash; the races and the
missing self-healing are proven, the link to the crashes is not.

**Unverified on hardware.** Every result above is from macOS (Apple clang 21, arm64) and the SDK's host_sim. 1.2.0
has not run on an MPC. Whether it stops the crashes is unknown until it has run on the Key 61 for a while.

**32-bit ARM review.** No `long`/pointer-size assumptions, no type punning or unaligned access, no 64-bit atomics
(the two atomics are `float` and `bool`, lock-free on ARMv7), no `std::rand`, no static initialisation on the audio
thread, no float-to-int cast that can see NaN, every printf format matches its argument. Denormals: the framework
flushes them around every `process()` call. The arm32 build compiles without warnings.

**Known framework races (not ours to fix).** TSan reports the SDK framework's own glue: `Plugin::internalSetSampleRate`,
`internalSetBlockSize`, `internalResume` and the dispatcher writing `sampleRate_`, `blockSize_`, `prepared_`,
`numMidiIn_`, `currentProgram_` on the UI thread while `internalProcess` reads them. Every SDK plugin shares them.
`tools/check_sanitizers.sh` lists them separately and fails only on reports in this plugin's code.

## Skin

**MAIN** is the hardware's front panel, rearranged for the MPC. The hardware is a 2U rack unit, gold-orange
anodised, with rounded dark-outlined section boxes, black knobs with a pointer and dotted scales ending in small
triangles, chrome bat toggles with coloured jewels (red for In, blue for the L/R-M/S switch), stepped Focus switches
and a red power lamp. The skin keeps all of that: the gradient faceplate with brushed grain and rack ears, the section
boxes, beaked black knobs on dotted scales with end triangles, bat toggles with red and blue jewels, a stepped
selector for Focus and Listen To (the lit legend is the setting), amber "In" LEDs, the red lamp.

Interpretations (the hardware has no MPC to fit):

* The hardware runs left to right (Input, 2nd, THD mixer, 3rd, monitoring, output, meters). The MPC's Q-Links are
  four rows of four, so the panel is three bands, one Q-Link row each: 2ND (Drive, Level, Shape, Focus), 3RD (the
  same), master (Input, Mix, Output, Listen To). Each band's centre box is its Q-Link rectangle. Touch-only switches
  sit outside it: the In toggles on the left, Works On, Signal Path, Stereo Mode and Quality on the right.
* The hardware's Style switch, THD balance knob and meters have no parameter in the plugin (the parameter list is
  fixed since 1.0), so they are not drawn. The SDK has no meter widget.
* The values on the pills are the MPC's own text (it draws them over the skin); the previews approximate it.
* The MPC draws its Q-Link frame in orange, which barely shows on a gold panel. Each frame therefore runs in a
  shallow dark channel round the knob box (unlit it reads as a recess; lit, the orange line sits on a dark bed).
  Whether that is enough on the device's screen is unverified.

**BENT** is the house circuit-board page (`bent_board.py`): REV GC-27 (was GC-8, which Revolver already had), gold solder mask, a tuning-fork mascot
ringing at its 2nd and 3rd overtones, the 8 bends in the usual slots (top row 4 knobs, bottom row Body, Bloom, the
Rail segmented switch, the Bend toggle). On this Mac Bahnschrift and Consolas are substituted for the previews; the
PC renders them with the real fonts.

Q-Links (RowTopDown, both pages): MAIN rows as above; BENT top row Gate Bias, Rectify, Ring, Regen, bottom row Body,
Bloom, Rail, Bend. Program Mode: 2nd Drive, 2nd Level, 3rd Drive, 3rd Level / 2nd Shape, 3rd Shape, Mix, Output /
Input, 2nd Focus, 3rd Focus, Listen To / Gate Bias, Rectify, Ring, Regen. No native MenuOverlay anywhere.

## CPU

This Mac (Apple silicon), DSP test, test signal included: stock HQ 0.62 %, stock Eco 0.31 %, every bend at once
(HQ) 1.41 % of one core (it varies by a few hundredths from run to run). host_sim: 0.44 % per 128-frame block on
average, worst block 0.71 %. The Key 61's
Cortex-A17 is several times slower: expect a few percent of one core, more with Bend up. Unmeasured on the device.
