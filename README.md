# Schematic Amp Sim

A guitar amp simulator that solves the real circuit instead of imitating it. Each amp is
transcribed from its schematic into a text netlist, and the plugin runs a nonlinear circuit solver
on it in real time: preamp stages, tone stack, phase inverter, output tubes and transformer included.

VST3 plug-in and standalone application for Windows, built with C++20 and [JUCE](https://juce.com). It can also run neural
[Neural Amp Modeler](https://www.neuralampmodeler.com) models (amp, cabinet and pedal). Versión en español: [README.es.md](README.es.md).

<p align="center">
  <img src="docs/images/amp-british-800.png" alt="Schematic Amp Sim: the Amp page, with the British 800" width="800">
</p>

## Screenshots

Every amp has its own colours, and the amp list (on the left) is grouped by character: clean, crunch, high-gain and bass. Four of the thirty-two circuit amps:

<p align="center">
  <img src="docs/images/amps.png" alt="American Twin, British Plexi, British 800 KK and American Lead C+" width="800">
</p>

The **Rack**: every module in signal order, with a **+** to add more; the panel of the selected module opens below (here the amp, with its condition: tubes, bias, noise, wear).

<p align="center">
  <img src="docs/images/rack.png" alt="The rack: noise gate, transparent drive, fuzz, amp, cabinet, rotary speaker, delay and spring reverb" width="800">
</p>

The modules, each with its own presets: **compressor, overdrive, transparent drive** and fuzz and boost; **phaser, chorus** (with the Classic, Poly and Studio modes), vibe, **rotary speaker**, tremolo and flanger; **delay, tape echo, reverb and spring reverb**; **EQ, acoustic simulator**, wah, limiter, an **analog octaver**, a **harmonizer**, a **BBD analog delay**, a **bitcrusher**, a **sustain-layers** pedal and a **distortion** module (a DS-1 style circuit so far). The **Cabinet** module has two impulse responses with their curves, the A / B blend, the speaker dynamics and the stereo controls, and a NAM cabinet model.

<p align="center">
  <img src="docs/images/modules-drive.png" alt="Compressor, overdrive, transparent drive, fuzz and boost" width="800">
</p>

The **NAM Loader** amp runs a Neural Amp Modeler model in place of the circuits; the **Tuner** is a chromatic tuner with tunings and strings.

The newest amps (version 0.8): the German Fireball, the German Quad, the British Silver and the American Class A.

<p align="center">
  <img src="docs/images/amps-new.png" alt="German Fireball, German Quad, British Silver and American Class A" width="800">
</p>

The **Tuner** page has an arc dial, the strings of the chosen tuning, the pitch of the last seconds and the input level:

<p align="center">
  <img src="docs/images/tuner.png" alt="The tuner: the strings of the standard tuning, an arc dial, the pitch history and the input level" width="800">
</p>

(The pictures are rendered by the editor itself: see "Repository layout" for how to regenerate them.)

## Download

Get the latest version from the [Releases page](https://github.com/nicolasquijano/SchematicAmpSim/releases) (Windows 10/11, 64-bit, any VST3 host):

- **`SchematicAmpSim-<version>-win64-setup.exe`**: the installer. It lets you choose what to install: the **VST3 plug-in** (into the VST3 folder of all
  users, `C:\Program Files\Common Files\VST3`, or of the current user only), the **standalone application** (runs without a DAW, with a Start menu
  entry), or both.
- **`SchematicAmpSim-<version>-win64.zip`**: the plugin bundle on its own, to copy into your VST3 folder by hand.
- **`SchematicAmpSim-<version>-win64-standalone.zip`**: the standalone application on its own.

If you installed the plug-in, rescan the plugins in your DAW. The current version is a **beta** (see the [changelog](CHANGELOG.md)): the saved-project format may
still change between 0.x versions. Versioning and the steps of a release are in [docs/RELEASING.md](docs/RELEASING.md).

## Features

- **Circuit-level modelling.** Modified nodal analysis with a DK-style discretisation (trapezoidal
  capacitors, coupled inductors), Newton iteration with line search and a bounded continuation
  fallback. Devices: Koren triodes and pentodes (12AX7-type, EL34, EL84, 6V6, 6L6, 6550), diodes, BJTs, op-amps.
- **Amps are data, not code.** Each amp is a folder with a netlist and an `amp.json` that maps
  knobs, input jacks, presence, supply and output level onto circuit elements. Adding an amp means
  adding files; nothing is recompiled except to embed them.
- **Thirty-two amps included** (plus the NAM Loader) (display names are deliberately generic):
  | Name | Circuit |
  |---|---|
  | British 800 | Cascading-gain preamp, 100 W-class EL34 power amp, High and Low input jacks |
  | British Plexi | Vintage 100 W-class EL34 head, two channels with jumper |
  | SLSH 100W | Modern 100 W head, 6550 output stage, two modes |
  | American Twin | Two-channel 85 W+ blackface-style amp, 12AT7 phase inverter, four 6L6GC on fixed bias with its optical vibrato and spring reverb (driver and recovery tubes as circuit, the spring tank behavioural) |
  | American 5051 | Modern high-gain 120 W head: two channels (Rhythm with a Crunch voicing, Lead) through six gain stages, Marshall-type tone stack, 12AX7 phase inverter with presence and resonance in the feedback loop, four 6L6GC |
  | American Triple Stack | Three-channel modern high-gain 100 W+ head: a clean channel with a Pushed voicing and two high-gain channels each with Raw, Vintage and Modern voicings, three tone stacks, a shared 12AX7 gain chain with a cathode follower, four 6L6GC, silicon rectifier. Presence in the feedback loop; the effects loop and the channel switching are not modelled |
  | American Bass 50 | 1959-style 50 W tweed bass head: bright and normal channels with #1 and #2 inputs (jumpered or not), 12AY7 / 12AX7 preamp with cathode follower, the 250p / 56k tone stack, long-tailed phase inverter with 27k negative feedback and presence, two 6L6GC with fixed bias, GZ34 rectifier and choke |
  | British Hi-Fi | High-headroom 100 W head with huge transformers: brilliant and normal channels (a 1000p or a 22n coupling) mixed into a double triode, the passive 1000p / 220p treble, middle and bass stack, master volume, long-tailed 12AX7 phase inverter with the feedback injected into its tail and a presence network, four EL34 on fixed bias, silicon bridge supply with three filtered HT stages |
  | British Or | Early-70s 120 W head: one input into two identical 12AX7 stages around the Orange tone circuit (1n5 / 10n treble, 1M bass, two 100k) and a gain pot, a six-position FAC switch (a ladder of 4n7 to 330p that cuts more bass at each step, selected with the channel list), a cathodyne inverter, four EL34 with a choke-fed screen supply and 15k negative feedback into the first triode's cathode with a BOOST control (2 mH / 0.47u). No master volume |
  | American Bass 300 | 1972-style 300 W tube bass head: two channels (Bright and Normal inputs), the Ultra Lo and Ultra Hi switches, a Baxandall-type bass and treble stack, the mid-range network with its toroidal inductor and three frequencies, a 6C4 cathode follower, a cathodyne phase inverter with 12BH7 cathode-follower drivers and six 6550 at 660 V. No negative feedback. The amp's own switches are drop-downs under its knobs |
  | British 800 KK | Signature high-gain head: the 2203 tube preamp with four KT88, plus a switchable Beast input stage (an NJM072 gain stage with two notches, **ASSAULT** knob, solved as its own circuit in front of the preamp) and an approximated noise **GATE** (a downward expander) |
  | American Lead C+ | 1980s-style three-mode lead head: Clean, Crunch and Lead modes with the shift and boost switches, Bright switches, a Master and a Lead Master wired as wiper dividers, a five-band graphic equaliser inside the amp (60 Hz to 6.6 kHz, ±12 dB), four 6L6GC. No reverb or Simul-Class switch |
  | American Clean 120 | Solid-state 120 W two-channel combo-style amp: a discrete-op-amp preamp with a distortion switch, Bright and Hi-Treble controls, the spring reverb block and a power stage modelled on one op-amp; Low and High input jacks, stereo chorus available in the rack as the JC mode |
  | American 5153 | Three-channel 120 W modern high-gain head (Green, Blue and Red channels with their own gain, low, mid, high and volume), a four-stage preamp split in three netlists, a long-tailed phase inverter and four 6L6GC. The feedback, presence and resonance board is assumed |
  | British Dual 100 | 2000s 100 W two-channel EL34 head: Classic and Ultra channels picked by a relay (each with its GAIN and VOLUME, two gain-mode switches), V1 to V3 with a cathode follower, the Marshall-type tone stack, long-tailed ECC83 phase inverter with negative feedback and PRESENCE, four EL34. Some values are the best reading of a scan; the effects loop, the reverb and the footswitch are not modelled |
  | British 900 | 1990 100 W single-channel EL34 head (Marshall JCM900 Master Volume, models 2100 / 2500): V1a, V1b behind GAIN 1, V2a behind GAIN 2 and a three-diode clipping network, V2b cathode follower, the Marshall-type tone stack, the master volume, a long-tailed ECC83 phase inverter with negative feedback and PRESENCE, four EL34 on fixed bias. The effects loop, the input zeners and the bias supply (replaced by a fixed bias) are not modelled |
  | German Ultra | 120 W two-channel EL34 head: a shared V1a, then an Overdrive channel (three ECC83 stages, a cathode follower and its tone stack) or a Clean channel (V4b and its own tone stack, with PRESENCE) picked with the CHANNEL selector, V5a / V5b and a master, long-tailed ECC83 phase inverter with negative feedback and PRESENCE, four EL34. The effects loop, the line output and the feedback optocoupler are not modelled; a few drawing values are assumed |
  | German Fireball | Two-channel 100 W head (ENGL E635 schematic): a shared V5A, CLEAN GAIN / LEAD GAIN into V5B, the Clean / Lead relays (the lead channel goes through V6A), V6B, a shared TREBLE / BASS / MIDDLE stack, LEAD VOLUME, the V7A cathode follower, V7B and a MASTER, long-tailed ECC83 phase inverter with series PRESENCE feedback, four 6L6GC. The effects loop (bypassed), the mid boost, bottom and bright switches, the noise gate and the Master B are not modelled |
  | German Trio | 100 W three-channel EL34 head: a shared V1A, then Clean (its own tone stack and BRIGHT), Crunch or Lead (two more ECC83 stages and a cathode follower, and a second tone stack) picked with the CHANNEL selector, V4A / V4B, DEEP and two masters (selector MASTER), long-tailed ECC83 phase inverter with high-frequency feedback and PRESENCE, four EL34. The effects loop is in bypass and the separate presence pots of the channels are one knob; a few drawing values are assumed |
  | German Trio II | The same family as the German Trio (100 W, three channels, four EL34) with the tone stacks of its successor: a Clean channel with its own EQ in front of the gain pot, one stack for Crunch and Lead (with a BASS BOOST switch), the same DEEP, masters and PRESENCE; effects loop in bypass, one PRESENCE knob |
  | British Class A | Class A 30 W combo-style amp (Top Boost reissue drawing): Normal channel straight to the phase inverter, Brilliant channel through the Treble / Bass network, Cut control, four cathode-biased EL84 with no negative feedback (no vibrato or reverb) |
  | American Tweed | 1950s-style 12 W tweed combo: two channels with interactive volume pots and a tone control, 12AY7 / 12AX7 preamp, cathodyne phase inverter, two cathode-biased 6V6GT, no negative feedback, high-impedance 5Y3GT rectifier supply |
  | American Deluxe | 1960s-style 22 W blackface combo: Normal and Vibrato channels (12AX7 preamp, Fender tone stack with a fixed middle), the reverb driver and recovery with its spring tank and the optical vibrato, a 12AT7 long-tailed phase inverter with the 820 ohm feedback, two 6V6GT on fixed bias, 5AR4 rectifier supply (reverb and vibrato are behavioural where the drawing has transformers and springs) |
  | American Boutique | 100 W overdrive head in the style of a famous hand-built amp: a single input into a Fender-style stack with Treble, Middle, Bass, a Rock / Jazz switch, a Deep and a Bright switch, a Clean / Overdrive channel switch (two extra gain stages with Level and Ratio), Master, a long-tailed 12AX7 phase inverter with Presence and 4.7k negative feedback, four 6L6GC and the Twin's output transformer. The FET input and the 100 / 50 W switch are not modelled |
  | American Lead 100 | 100 W two-channel super-lead head: a Clean / Crunch channel (V1a, with Crunch / Clean and Bright switches) and an Overdrive lead channel (V2a, V2b), both into V3b + V3a, the FX loop wired through, V4b + V4a, a Marshall-type tone stack, two Master volumes and the optocoupler channel switching (Clean / Lead), a long-tailed 12AX7 phase inverter with Presence and negative feedback, four 6L6GC. The footswitch circuit and the FX jacks are not modelled |
  | British Mod 100 | 100 W modded-British three-mode head: Clean (V1A into a passive Bass / Treble stack and V1B), BE (the guitar into V2A) and HBE (V1A into V2A), a switched voicing network with Fat, V2B, Gain, V3A, a V3B cathode follower with the SAT clipper and the Voice switch, a Marshall-type stack with Middle and Master, a long-tailed 12AX7 phase inverter with Presence and 47k / 220k negative feedback, four EL34. The FX loop and the Line Out are not modelled |
  | British 45 | Early-1960s 40 W head (the JTM45 drawing): the Fender 5F6-A's tone stack and power amp with British valves, an ECC83 first stage with bright and normal channels (each with a full and a -6 dB input), two EL34 with a GZ34 rectifier. The tremolo of the drawing is not modelled |
  | American 18/30 | Boutique-style 18 W combo (a Bassbreaker 18/30 service diagram): a V1-A / V1-B cathode follower, then two channels picked by relays (the TREBLE / MIDDLE / BASS stack with its VOLUME, or a VOLUME and TONE channel), V2-A, a phase inverter and four EL84 |
  | Modern Bass 800 | 1990s solid-state 800 W bass head: input, the LO CUT and HI BOOST switches, the MID CONTOUR notch and a three-band active equaliser built from op-amps, with the power stage as one op-amp. No tubes: the Circuit page draws op-amps |
  | British Silver | 100 W two-channel EL34 head with a Rhythm / Lead relay (selector CHANNEL): V1a and V1b, a LED clipping network and LEAD MASTER in Lead, a RHYTHM CLIP selector, V2a, a V2b cathode follower, a Marshall-type stack with a two-section BASS, OUTPUT MASTER, a long-tailed ECC83 phase inverter with negative feedback and PRESENCE, four EL34. The effects loop is bypassed |
  | American Class A | 30 W Class A head, four EL84: Channel 1 (two ECC83 in parallel, volume with a bright cap, the Top Boost network) and Channel 2 (an EF86 stood in for by an ECC83, a six-position TONE switch), jacks Channel 1 / Channel 2 / Both; MASTER and CUT sit between the two phases after the inverter. Built from an image with a few assumptions |
  | German Quad | Four-channel 100 W EL34 head: Clean, Crunch, Lead 1 and Lead 2 through a shared V2A / V2B and their own tone stacks, BRIGHT switches on two channels, four EL34 with the voltages of the real amp. DEEP, the loops, MIX and the inserts are not modelled |
- **The loudspeaker is part of the circuit**: the output transformer drives a voice-coil resistance and inductance and the cone's mechanical resonance (typical 12 inch values scaled to each amp's load), so the amp's output voltage has the bass bump, the mid dip and the rising top of a tube amp into a real speaker. It can be turned off per amp with `"speaker_load": {"enabled": false}` in its `amp.json`. The output transformer also has winding capacitance and core loss (`transformer_parasitics`). The Lite mode does not reproduce the bump, the dip or the treble resonance.
- **Neural Amp Modeler** (the [NAM](https://www.neuralampmodeler.com) core, MIT, is fetched by CMake and never copied into the repository): the **NAM Loader** amp
  runs a `.nam` model in place of the circuits, with Drive, Level and a three-band tone; the **Cabinet** selector has a **NAM** mode for models of a speaker
  cabinet; the **Effects** page has a **NAM pedal** (overdrive, boost, fuzz) in front of the amp. The models are stored inside the project, so it opens on another
  machine with them. They run at the host rate: a model trained at another rate is flagged.
- **Delay and reverb** (Space page): a delay of up to 1.5 s (feedback, tone, ping-pong, an analog mode, tempo sync and a tap button) and a plate or hall reverb with
  decay, pre-delay, tone, low cut, modulation and **shimmer** (the tail shifted up an octave or a fifth and fed back), each with its own factory presets.
- **Phaser, chorus and vibe** (Mod page), each in front of the amp or after the cabinet: a four-stage phaser, a chorus with a Classic mode and a Poly mode, and a
  lamp-and-photocell vibe with Chorus and Vibrato modes.
- **Pitch shift** (Pitch tab): -12 to +12 semitones and fine tuning in cents, for dropped tunings, octaves or tuning the recording. A granular two-head shifter that works on chords; it adds about 12 ms of delay only while a shift is set.
- **Post equaliser** (EQ tab): five bands (low shelf, three bells, high shelf), a high-pass and a low-pass, with a draggable response curve and sixteen guitar presets (clean, blues, tight rhythm, lead, de-fizz, metal, jazz, country, classic rock, mix-ready, modern metal, stoner doom, funk, ambient, brighten a dark amp, quiet loudness) and a ten-band graphic EQ pedal with fourteen; it works on the final stereo signal, after the cabinet, so it shapes the result without changing how the amp distorts.
- **Standalone application and presets**: besides the VST3, `Schematic Amp Sim.exe` runs without a DAW (the gear button opens the audio settings: pick the ASIO driver of your interface (or Windows Audio exclusive mode) and the input channel of the guitar; the input starts muted to avoid feedback, unmute it once the monitoring is safe). The Presets button saves and loads the whole state as `.sasp` files in `%APPDATA%\Schematic Amp Sim\Presets`.
- **Quality modes**
  | Mode | What it does |
  |---|---|
  | Normal | Full circuit, 2x oversampling |
  | High | Full circuit, 4x oversampling |
  | Lite | Full preamp circuit, behavioural power amp fitted against the full circuit |
  | Eco | Lite plus tabulated tube curves and a lighter solver; the multi-stage preamp is split in parts |
  | Efficient | Full circuit with the preamp at 2x and the power amp at the host rate: lighter than Normal, close in tone |

  User amps (Amp Builder) play Lite and Eco in Normal.
- **Amp condition** (Effects page): output-tube type (EL34 / 6L6GC / 6550 on the amps with a fixed bias,
  re-biased to the same share of the tube's dissipation rating), a bias control with the plate current in mA
  read from the circuit, noise and hum (hiss at the input, mains hum that depends on the pickup), wear
  (emission loss of the tubes, capacitance loss of the electrolytics and the reservoir) and a "unit" number
  that draws component tolerances. Tubes, wear and unit rebuild the circuits, so they act in the Normal and
  High modes only; the Lite fit belongs to the stock amp. The hiss and hum levels, the wear laws and the
  tolerances are typical figures, not measurements of a particular amp (see `engine/include/sas/noise.h` and
  `engine/src/condition.cpp`). `tools/sas_bias_cal` computes the `bias_scale` of each alternative tube. A **SAG** knob (next to BIAS) sets how soft the supply is.
- **Circuit page:** the schematic of the amp with live level meters on every stage. Hover a component for a tip on what it does to the sound, change a resistor or
  capacitor with the wheel, swap the preamp tubes and the phase inverter (12AX7 / 12AT7 / 12AY7), and save the edits as the amp's own presets.
- **Amp Builder** (Builder page): design your own amp from blocks and play it. Pick a variant for each card (input, 1 to 5 gain stages, a cathode follower,
  a Marshall, Fender, Vox, Hiwatt or Baxandall stack, master, phase inverter, two or four power tubes); every build and every edit on the Circuit page is
  checked in the background (convergence, no oscillation, a hot input) and level matched to the factory amps, and a refused edit never reaches the sound.
  Each edit gets a quick check (the hot input at a few positions of the gain pots); **Save to My amps** runs the full check over every combination of the
  gain pots (about 15 s with five stages), and an amp that fails it cannot be saved.
  The result plays in one of eight slots (**User amp 1** to **8**) with its name, its colour and a generic face, is stored inside the project, and
  **Save to My amps** keeps it in `Documents\Schematic Amp Sim\Amps` for any project. Limits: one channel, Lite and Eco play it in Normal.
- **Cabinet page:** off, a simple filter, or two impulse responses (A and B, each with its response curve) mixed with an equal-power blend; both are stored inside the project. Speaker dynamics sit between the amp and the cabinet: cone excursion (the motor force falls and the suspension stiffens as the cone is pushed), voice-coil heating and cone break-up, with an Intense mode. The values are typical figures, tuned by ear. **Stereo** (the amp is mono inside): the Width knob puts impulse A in the left ear and B in the right one (two microphones, one on each side; 0 blends both into both ears), and Double adds automatic double tracking, a second take with a different, slowly modulated delay in each ear (8 to 30 ms), which also works with the cabinet filter or a single impulse. Both are off by default, which leaves the same signal in both ears. A mono track can feed the stereo output.
- **Tube-screamer style pedal** in front of the amp (drive, tone, level).
- **Compressor pedal** (Effects page, in front of everything else), solved as a circuit from a transcription of a classic compressor-pedal schematic (AionFX trace v1.0, `engine/data/compressor.net`): an LM13700 OTA gain cell, a transistor full-wave envelope detector and the feedback that closes the loop, with Sustain, Blend, Tone, Level and the Attack switch (which in the circuit selects fast or slow release). It needed two new devices in the engine: an Ebers-Moll NPN that saturates and the OTA. It costs about 9 % of a core while on. The transistor, OTA and diode values are typical figures; the drawing prints none.
- **Tuner** (Tuner page): McLeod pitch detection on the raw input (from about 25 Hz up to 1.4 kHz, within a cent on clean notes, without octave errors on a weak fundamental), chromatic or with **14 tunings** (guitar standard and dropped, open tunings, 7 strings, bass with 4 or 5 strings) that draw the strings and tell you which way to turn the peg. An arc dial with blue, green and red zones, the pitch of the last 8 seconds, the last note held for a moment, an input level bar with a **sensitivity** control, a reference pitch of 430 to 450 Hz and an option to mute the output while tuning.
- **Level matching** across amps, jacks and modes, so switching does not jump in volume.
- **Unit and wear**: the Unit selector picks an individual amp (component tolerances, repeatable) and Wear ages the tubes and capacitors.
- Fast parameter smoothing, no allocations on the audio thread; switching amps builds the new
  circuits on a worker thread and swaps them in without stopping audio.

## Parameters

Amp, Volume, Volume 2, Bass, Middle, Treble, Presence, Master, Power, Input, Output, Quality,
Cab (Off / Filter / IR / NAM), Jack (1-4), Vibrato (On, Speed, Intensity) and Reverb and Resonance (amps that have them), the pedal controls (On, Drive, Tone, Level), the noise gate, the guitar input (pickup, cable) and the amp condition (Power tubes, Bias, Noise and hum, Wear, Unit).
Which knobs apply depends on the selected amp. The editor has two pages: the **Rack** and the **Tuner**. Everything else is a module of the rack: the amp (with its
condition and speaker), the cabinet, a noise gate, a compressor, overdrives, a NAM pedal, a phaser, a chorus, a vibe, a pitch shifter, an equaliser, a delay and a
reverb. The noise gate, the amp and the cabinet are always there; the **+** tile adds the rest (up to twelve besides the amp, with more than one of most kinds), and you drag the tiles (or use the arrows) to put them in
any order: a reverb before the amp, two overdrives, a delay in front of the cabinet. Moving a module does not click, each unit shows what it costs in CPU, and
a mono module that follows a stereo one says that it sums it to mono. Projects and presets from before the rack open as they were: the order comes from the old
parameters and the sound does not change.

## Building

Requirements: Windows 10/11, Visual Studio 2022 Build Tools (MSVC), Git. CMake and Ninja are
taken from the Build Tools. Dependencies (JUCE 8.0.16, Catch2 3.16.1, nlohmann/json 3.11.3) are
fetched by CMake into `third_party/` on first configure.

```bat
build.cmd              :: configure and build everything
build.cmd test         :: ... and run the quick tests (about a minute and a half)
build.cmd test-all     :: ... and run every test, the slow ones too (run it before a release)
build.cmd target sas_tests
```

The plugin ends up in `build/plugin/SchematicAmpSim_artefacts/Release/VST3/`. To install, copy the
`Schematic Amp Sim.vst3` bundle contents to
`%LOCALAPPDATA%\Programs\Common\VST3\Schematic Amp Sim.vst3` (or `C:\Program Files\Common Files\VST3`)
with the DAW closed, then rescan plugins.

## Repository layout

```
engine/    solver library, no JUCE dependency (linear algebra, devices, circuit, netlist, oversampling, chain)
amps/      one folder per amp: amp.json + .net files, embedded into the build
plugin/    JUCE processor, editor, parameters, cabinet convolution
tests/     Catch2 unit tests and parity tests against reference data (170+ tests; the slow ones are tagged `[slow]`)
docs/      screenshots for this README (docs/images)
tools/     sas_bench, sas_bench_chain, sas_inspect, sas_fit_lite, sas_match_levels, sas_bias_cal, sas_compare
plugin/icon/ the application icon (VectorCraft file and PNGs)
golden/    reference output from the original Rust implementation
```

## Adding an amp

1. Create `amps/<id>/` with `preamp.net`, `poweramp.net` and `amp.json`.
2. Write the netlist (R, C, T triode, P pentode, D, Q, O op-amp, V/I sources, `.param`, `.xfmr`).
   Values accept SI suffixes and RKM notation (`4k7`, `2n2`).
3. In `amp.json`, map the knobs (pot type, taper, total resistance), jacks, presence and supply.
4. Run `sas_inspect <id>` to check DC operating points, then `sas_fit_lite <id>` to fit the Lite power
   amp and `sas_match_levels` to set the output trim.
5. Rebuild: amps are discovered by globbing `amps/*/amp.json` and embedded automatically.

## Regenerating the screenshots

The pictures in `docs/images` are rendered by the editor itself, headless, in the states shown above:

```bat
set SAS_SCREENSHOT_DIR=docs\images
build\tests\sas_plugin_tests.exe "readme screenshots"
```

## Status

Windows VST3 and the standalone application are released. A Linux build (VST3 and standalone, x86_64) is built and tested by GitHub Actions on Ubuntu but has not been tried in a Linux DAW yet. macOS (VST3 and Audio Unit, one binary for Apple Silicon and Intel) is built and tested by GitHub Actions on every push, but has not been tried on a real Mac yet and is not notarized. AAX (Pro Tools): the build is ready (`-DSAS_AAX_SDK_DIR=<Avid's AAX SDK>`, see `docs/RELEASING.md`) but there is no released AAX yet, because Pro Tools only loads plug-ins signed with Avid's tools. The Eco mode and the level
matching have been verified with tests, not yet extensively by ear.

## License and trademarks

All product names, trademarks and brands belong to their respective owners. This project is not
affiliated with or endorsed by any amplifier manufacturer; the circuits are independent
transcriptions made for educational and research purposes, and the amp names are generic.

Free software, licensed under the [GNU Affero General Public License v3.0](LICENSE). Contributions
are welcome under the same license. The plugin is built on JUCE (used under AGPLv3), Catch2 (BSL-1.0),
nlohmann/json (MIT) and the Neural Amp Modeler Core by Steven Atkinson (MIT; the NAM Loader amp runs its models).

ASIO is a trademark and software of Steinberg Media Technologies GmbH. The Windows standalone application is built with Steinberg's ASIO SDK, used under the GNU General Public License version 3.
