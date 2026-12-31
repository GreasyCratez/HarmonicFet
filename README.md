# HarmonicFet for MPC

A dual harmonic generator (saturation / distortion) insert effect for standalone MPCs, by GreasyCratez. Modelled on
the Vertigo Sound **VSM-3** Mix Satellite: two generator circuits make distortion products and mix them under your
untouched dry signal.

* **2ND (FET):** even harmonics. Warm and thick: a pure 2nd harmonic at low drive, an octave-up "crush" when pushed.
* **3RD (zener):** odd harmonics. Bright and clear, exciter-like: a pure 3rd at low drive, a symmetric hard clip when
  pushed.
* Per section: Drive, Level, Shape (a gentle low-pass on the harmonics only), Focus band (Full, Low, Mid, High) and
  Works On (both channels, L / Mid only, R / Side only). Parallel or serial, stereo or mid/side, Listen To (All, the
  added harmonics only, Mid, Side), HQ 2x oversampling or Eco.
* **BENT page:** seven circuit bends on a hand-drawn gold board, plus a Bend switch. Bend down is the stock plugin,
  bit for bit.

![MAIN](docs/screenshots/harmonicfet.png)

HarmonicFet 1.2.1 is **Twin Harmonic** renamed and reworked: same plugin id, same parameters, same programs. It has
been tested on a computer only so far (see [What is verified](#what-is-verified-and-what-is-not)).

## Install

1. The MPC needs **MPC OS 3.10.1 or later**. On the MPC: **Menu > Preferences > Enhancements (Beta)**, turn on
   **Enable Enhancements** and **External Plugin Support**, accept the warning, then restart the MPC.
2. Unzip `harmonicfet-1.2.0-mpc.zip` and copy the folder `GreasyCratez - VST - HarmonicFet` into a folder named
   exactly `VST2 Plugins` at the top of a USB stick, an SD card or the MPC's internal drive. One folder works on every
   model, 32-bit and 64-bit.
3. **If Twin Harmonic is installed, delete its folder `GreasyCratez - VST - Twin Harmonic`.** HarmonicFet has the
   same plugin id, and two plugins with one id confuse the MPC. Projects saved with Twin Harmonic should then open
   with HarmonicFet in its place (same id, same parameters in the same order); this has not been tried on an MPC yet.
4. Restart the MPC. On an audio, drum or plugin track, add an insert effect: **External VST Plugins > GreasyCratez >
   HarmonicFet**.

To remove it, delete the folder.

**MPC Sample:** HarmonicFet runs as a Knob FX (firmware v1.4.0 or later; **MIDI Config > Dev Enhancements (Beta)**,
then **Custom Plug-In Support**). Put the MPC Sample in SD Card Access mode, copy the folder into `VST2 Plugins` on
its microSD card, and remove an old `GreasyCratez - VST - Twin Harmonic` folder there too. The six knobs below are the
whole UI; everything else stays at the Init values (both sections on, parallel, stereo, full band, Bend down).

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| normal | 2 Drive | 3 Drive | Mix |
| SHIFT | 2 Shape | 3 Shape | Input |

## The screen

| Page | What | Q-Links (rows, top to bottom) |
|---|---|---|
| MAIN | The rack panel: 2ND band, 3RD band, master band. Each band's centre box is its Q-Link row. The switches on the left and right of each band are touch only. | 2nd Drive, 2nd Level, 2nd Shape, 2nd Focus / 3rd Drive, 3rd Level, 3rd Shape, 3rd Focus / Input, Mix, Output, Listen To |
| BENT | The circuit board, REV GC-27. | Gate Bias, Rectify, Ring, Regen / Body, Bloom, Rail, Bend |

On MAIN, the left box of each section holds its **In** toggle (the amber lamp is on while it is in). The right boxes
hold **Works On** for each section, and **Path** (Parallel / Serial), **Stereo** (L / R or Mid / Side) and
**Quality** (HQ 2x / Eco). Tap a toggle to flip it, or tap a word to pick that setting; the lit word is the current
one. Focus and Listen To are stepped knobs: turn the Q-Link or tap a word.

In Program Mode the 16 Q-Links are: 2nd Drive, 2nd Level, 3rd Drive, 3rd Level / 2nd Shape, 3rd Shape, Mix, Output /
Input, 2nd Focus, 3rd Focus, Listen To / Gate Bias, Rectify, Ring, Regen.

Every page: [MAIN](docs/skin-preview/HarmonicFet%20-%20MAIN.png), [BENT](docs/skin-preview/HarmonicFet%20-%20BENT.png).

## Parameters

| # | Name | Range (default) | What it does |
|---|---|---|---|
| 0 | Output | -24 … +12 dB (0) | Master output level. |
| 1 | Input | -12 … +24 dB (0) | Gain into the whole plugin. Hotter input = more harmonics from both sections. |
| 2 | Mix | 0 … 100 % (100) | How much of the generated harmonics is added to the dry signal. At 0 % the plugin is clean. |
| 3 / 9 | 2nd Harmonic / 3rd Harmonic | Off, On (On) | Switches a section in or out (click-free). |
| 4 / 10 | 2nd Drive / 3rd Drive | 0 … 100 % (40) | How hard the generator is driven: subtle saturation at the bottom, heavy distortion at the top. Level-compensated. |
| 5 / 11 | 2nd Level / 3rd Level | -30 … +12 dB (-6) | Level of that section's harmonics in the mix. |
| 6 / 12 | 2nd Shape / 3rd Shape | 20 kHz … 700 Hz (8.7 kHz) | Gentle (12 dB/oct) low-pass on the generated harmonics only. Turn it up to round off the high-order harmonics. |
| 7 / 13 | 2nd Focus / 3rd Focus | Full, Low, Mid, High (Full) | What the generator listens to: everything, below 250 Hz, 250 Hz – 3 kHz, or above 3 kHz. |
| 8 / 14 | 2nd Works On / 3rd Works On | Both, L / Mid, R / Side (Both) | Which channel the section works on: left or right in L / R mode, centre or sides in Mid / Side mode. |
| 15 | Signal Path | Parallel, Serial (Parallel) | Parallel: both sections hear the input. Serial: the 3rd also hears what the 2nd added. |
| 16 | Stereo Mode | L / R, Mid / Side (L / R) | Process left / right, or mid / side (encoded on the way in, decoded on the way out). |
| 17 | Listen To | All, Added, Mid, Side (All) | Added: only what the generators add. Mid / Side: audition the processed centre or sides. Set it back to All when you are done. |
| 18 | Quality | Eco, HQ 2x (HQ 2x) | HQ runs the generators 2x oversampled (less aliasing at high drive). Eco halves the CPU cost. |
| 19 | Gate Bias | 0 … 100 % (0) | BENT. Starves the FET's gate bias: gated, sputtering dying-battery fuzz. |
| 20 | Rectify | 0 … 100 % (0) | BENT. A full-wave rectifier in front of the generators: the octave above, then its harmonics. |
| 21 | Ring | 0 … 100 % (0) | BENT. The 2ND output ring-modulates the 3RD: bell-like, inharmonic sum and difference tones. |
| 22 | Regen | 0 … 100 % (0) | BENT. Output fed back into the input through a coupling cap: a squeal whose pitch follows the knob and rings on after the input stops. Bounded, but loud near the top. |
| 23 | Body | 0 … 100 % (0) | BENT. A finger on the FET's gate: mains hum, hiss, crackles, a slow wobble. |
| 24 | Bloom | Thin 100 … Stock … Bloom 100 (Stock) | BENT. The coupling cap swapped. Thin: a smaller cap, thin and bright. Bloom: a bigger cap, lows that choke on loud notes and swell back. |
| 25 | Rail | 18V, 9V, Starve (18V) | BENT. The supply. 18V is stock headroom; 9V clips earlier and lopsided; Starve sags and sputters under load. |
| 26 | Bend | Off, On (Off) | BENT. The master switch. Off: the stock plugin, bit for bit, whatever the bend knobs say. |

Parameters 19-26 are new in 1.2.0, appended after the old ones, so Twin Harmonic projects keep their settings and
load with Bend off. 1.2.0 renamed "Smooth" to "Shape" and "Band" to "Focus" (as on the hardware's panel); ids and
values are unchanged.

## Presets

Init, Warm Glue, Air Exciter, Bass Thickener, Mid Bite, Serial Heat, Wide Sparkle, Crushed Drums (as in Twin Harmonic),
then **Bent: Dying Battery** (Gate Bias + Starve), **Bent: Octave Fuzz** (Rectify on 9V), **Bent: Ring Bells** (Ring,
serial, thinned), **Bent: Feedback Squeal** (Regen with a touch of Body), **Bent: Hot Finger** (Body and Bloom on 9V).

## Tips

- Start with Listen To on **Added** to hear exactly what you are adding, set Drive / Shape / Focus by ear, then switch
  back to All and bring the Level up from the bottom.
- Bass that reads on small speakers: 2nd, Focus Low, Shape around 70-90 % (2 kHz down to 1 kHz).
- Width without touching the centre: Stereo Mode Mid / Side, 3rd Works On **R / Side**, Focus High.
- The harmonic amount depends on the input level, like any analogue saturator. Use Input to find the sweet spot and
  Output to give the level back.
- BENT: flip Bend up first, then bring one bend in at a time. High Regen keeps squealing after the input stops; turn
  Output down before you go there.

## How it works

- Each generator outputs harmonics only: a level follower and a pre-computed "describing function" table remove the
  fundamental (3RD) and the DC shift (2ND) that a plain waveshaper adds. Bench test (`tests/measure.cpp`, 1 kHz sine):
  the fundamental left in the generator output is about 100 dB below the wanted harmonic at moderate drive; the 2ND
  makes even harmonics only, the 3RD odd only. On transients the follower lags, so a little of the fundamental comes
  through; that is part of the sound.
- The dry signal is never filtered, delayed or oversampled. Latency is zero.
- The 2x oversampler is a polyphase IIR half-band filter (about 70 dB image rejection). At very high drive with bright
  material some aliasing remains, more in Eco.
- Changing Focus or Quality while audio plays can click once.
- Not implemented: metering (the hardware's meters, Style switch and THD balance have no counterpart here).

More in [docs/DESIGN.md](docs/DESIGN.md).

## What is verified, and what is not

Verified on a computer (macOS, the SDK's host simulator and tests):

- The stock sound is Twin Harmonic 1.1.0's, bit for bit (DSP test against a frozen copy of 1.1.0), and Bend down is
  bit-identical to it whatever the bend knobs say.
- The SDK validator passes (0 errors, 0 warnings) and host_sim passes (20 of 20).
- A stress test that does what the MPC's screen does while audio plays (suspend/resume, sample-rate and block-size
  changes, parameter writes, program changes, saving and loading) runs clean under AddressSanitizer,
  UndefinedBehaviorSanitizer and ThreadSanitizer, with no data race in the plugin's code. The same test gets 59 race reports
  in Twin Harmonic 1.1.0's code, and 1.1.0 goes silent for good after one bad parameter value; 1.2.0 recovers.

**On hardware:** 1.2.0 was installed on an MPC Key 61 (MPC OS 3.10.1.12) and tested by the user on 2026-12-08
(recorded in [tested.json](tested.json)); the release zips hold exactly the files that ran there. Still unknown:

- whether it fixes the crashes Twin Harmonic had on the MPC Key 61 (the likely cause is fixed; the link is not
  proven, because no crash log exists);
- CPU on the device; whether Twin Harmonic projects reopen with HarmonicFet; the MPC Sample Knob FX mapping (not
  tried on an MPC Sample).

## CPU

On this computer: 0.62 % of one core (HQ), 0.31 % (Eco), 1.41 % with every bend up at once; host_sim 0.44 % per
128-frame block. The MPC's processor is several times slower: expect a few percent of one core, a little more with
Bend up. Not yet measured on an MPC.

## Build

The project lives in the Akai MPC Plugin SDK's `plugins/` folder: clone the SDK, then put this folder in
`plugins/HarmonicFet` (or set `MPC_SDK` to the SDK's path). With a Python that has Pillow and numpy:

```
python tools/build_all.py        # DSP tests, skin + previews, native + arm32 + arm64, validation, host_sim, dist/ zip
python tools/build_all.py test   # DSP tests only
tools/check_sanitizers.sh        # macOS / Linux: DSP tests and the end-to-end stress test under ASan/UBSan and TSan
```

## Changes

* **1.2.2** (2026-12-14): the Greasy.wtf mark replaces the old logo on the panel; refreshed screenshot. Sound and parameters unchanged.
* **1.2.1** (2026-12-12): picking a preset in the MPC's PRESET menu now moves the knobs on the screen to the preset's values. Before, the sound changed but the knobs kept showing the old settings. Sound and parameters unchanged.
* **1.2.0** Renamed Twin Harmonic -> HarmonicFet (same id, parameters and programs). Crash hardening: the MPC's
  screen thread no longer touches the audio state, a real tail length, bad values heal themselves (see
  [docs/DESIGN.md](docs/DESIGN.md)). New skin modelled on the hardware's front panel, Q-Links in rows. BENT page:
  eight parameters appended, five Bent programs.
* **1.1.0 and earlier** Twin Harmonic.

## Release

`python tools/release.py` checks `catalog/harmonicfet.json` and makes the OpenMPC release zips, SHA-256 sums and the catalog pull-request text in `release/harmonicfet/`; `tools/check_linux.sh` (Linux or WSL) adds the arm32 libc-import check and the sanitizer runs. The steps from version bump to catalog pull request are in [docs/RELEASING.md](docs/RELEASING.md). HarmonicFet 1.2.0 is its first public release (GitHub release `v1.2.0`, OpenMPC catalog id `harmonicfet`).

## Contact

Found a bug? Open an issue here with the plugin version, your MPC model and MPC OS version.
Anything else: [support@greasy.wtf](mailto:support@greasy.wtf). New releases and announcements:
[Discord](https://greasy.wtf/discord). Made something with it? We love being tagged:
[X @GreasyCratez](https://x.com/GreasyCratez) · [Instagram @greasy.wtf](https://instagram.com/greasy.wtf),
or post it in #show-and-tell on [Discord](https://greasy.wtf/discord).
All GreasyCratez plugins: [greasy.wtf/cratez](https://greasy.wtf/cratez) and [mpcplug.com](https://mpcplug.com).
The plugins are free. [Leave a tip](https://ko-fi.com/greazy).

## Licence and credits

MIT ([LICENSE](LICENSE)). All DSP is original. The half-band allpass coefficients are the public-domain 8th-order
"steep" polyphase set published on musicdsp.org. Skin font: Barlow Semi Condensed (SIL Open Font License,
[tools/fonts/OFL.txt](tools/fonts/OFL.txt)). BENT page notes: Sedgwick Ave (SIL Open Font License,
[tools/fonts/OFL-SedgwickAve.txt](tools/fonts/OFL-SedgwickAve.txt)). Built with Akai's MPC Plugin SDK.

VSM-3 and Vertigo Sound are trademarks of their owner. HarmonicFet is an unofficial tribute: not affiliated with or
endorsed by Vertigo Sound, Akai Professional or inMusic. The DSP is original; it is not a circuit model of the unit
and will not sound identical to it.
