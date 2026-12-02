#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "RackState.h"
#include "UserAmps.h"
#include "sas/amp_def.h"
#include "sas/chain.h"
#include "sas/boost.h"
#include "sas/chorus.h"
#include "sas/limiter.h"
#include "sas/tape.h"
#include "sas/fuzz.h"
#include "sas/flanger.h"
#include "sas/tremolo.h"
#include "sas/wah.h"
#include "sas/condition.h"
#include "sas/delay.h"
#include "sas/eq.h"
#include "sas/gate.h"
#include "sas/phaser.h"
#include "sas/rack_modules.h"
#include "sas/pitch_shifter.h"
#include "sas/plate.h"
#include "sas/spectrum.h"
#include "sas/stereo.h"
#include "sas/vibe.h"
#include "sas/tuner.h"

#include "sas/multi_ir.h"

namespace ids {
inline constexpr const char* amp = "amp";
// Knob slots: each amp's amp.json "ui" block says which slot drives which of its knobs.
inline constexpr const char* volume = "volume";
inline constexpr const char* volume2 = "volume2";
// The gain pots 4 and 5 of a built amp with that many gain stages (1 to 3 play on volume, volume2 and clean_gain); declared at the end of
// the layout, after every older parameter.
inline constexpr const char* gain4 = "gain4";
inline constexpr const char* gain5 = "gain5";
inline constexpr const char* bass = "bass";
inline constexpr const char* middle = "middle";
inline constexpr const char* treble = "treble";
inline constexpr const char* presence = "presence";
inline constexpr const char* master = "master";
inline constexpr const char* power = "power";
inline constexpr const char* aeq[5] = {"aeq1", "aeq2", "aeq3", "aeq4", "aeq5"};  // the amp's graphic equaliser sliders, 0 .. 10, 5 is flat
inline constexpr const char* resonance = "resonance";  // power-amp feedback shaping (amps that have it)
// A second set of tone controls for amps with two channels (the clean channel of the German Ultra): "clean_*" slots.
inline constexpr const char* cleanGain = "clean_gain";
inline constexpr const char* cleanTreble = "clean_treble";
inline constexpr const char* cleanMiddle = "clean_middle";
inline constexpr const char* cleanBass = "clean_bass";
inline constexpr const char* cleanPresence = "clean_presence";
inline constexpr const char* cleanVolume = "clean_volume";
inline constexpr const char* vibSpeed = "vib_speed";          // optical tremolo (amps that have one)
inline constexpr const char* vibIntensity = "vib_intensity";
inline constexpr const char* vibOn = "vib_on";
inline constexpr const char* reverb = "reverb";  // spring reverb level (amps that have one)
inline constexpr const char* input = "input";
inline constexpr const char* output = "output";
inline constexpr const char* quality = "quality";
inline constexpr const char* cab = "cab";
inline constexpr const char* mixLevelA = "mix_level_a";  // the mixer of a parallel: level, pan and phase of each lane
inline constexpr const char* mixLevelB = "mix_level_b";
inline constexpr const char* mixPanA = "mix_pan_a";
inline constexpr const char* mixPanB = "mix_pan_b";
inline constexpr const char* mixInvertB = "mix_invert_b";
inline constexpr const char* ampOn = "amp_on";  // the amp module is on (off: the signal goes past it)
inline constexpr const char* cabOn = "cab_on";  // the cabinet module is on (off: the raw amp)
inline constexpr const char* jack = "jack";
inline constexpr const char* levelMatch = "level_match";
inline constexpr const char* sel[6] = {"sel1", "sel2", "sel3", "sel4", "sel5", "sel6"};  // the amp's own switches (amp.json "selectors"), 5 positions at most
inline constexpr const char* tsOn = "ts_on";
inline constexpr const char* tsDrive = "ts_drive";
inline constexpr const char* tsTone = "ts_tone";
inline constexpr const char* tsLevel = "ts_level";
inline constexpr const char* tsModel = "ts_model";  // Tube Screamer / SD-1 / BD-2 / RAT (an older project has no value: the Tube Screamer)
inline constexpr const char* pickup = "pickup";  // guitar impedance: Off / single coil / humbucker / P-90
inline constexpr const char* cable = "cable";    // cable length in metres
inline constexpr const char* eqOn = "eq_on";  // the post equaliser: eight bands, a high-pass and a low-pass
inline constexpr const char* eqHpf = "eq_hpf";
inline constexpr const char* eqLpf = "eq_lpf";
inline constexpr const char* eqFreq[8] = {"eq1_freq", "eq2_freq", "eq3_freq", "eq4_freq", "eq5_freq", "eq6_freq", "eq7_freq", "eq8_freq"};
inline constexpr const char* eqGain[8] = {"eq1_gain", "eq2_gain", "eq3_gain", "eq4_gain", "eq5_gain", "eq6_gain", "eq7_gain", "eq8_gain"};
inline constexpr const char* eqQ[8] = {"eq1_q", "eq2_q", "eq3_q", "eq4_q", "eq5_q", "eq6_q", "eq7_q", "eq8_q"};
inline constexpr const char* pitch = "pitch";            // pitch shift in semitones (0 = off)
inline constexpr const char* pitchFine = "pitch_fine";   // and in cents
inline constexpr const char* gateOn = "gate_on";
inline constexpr const char* gateThreshold = "gate_threshold";
inline constexpr const char* gateRelease = "gate_release";
inline constexpr const char* sag = "sag";      // the supply's softness, 5 = as drawn: lower is stiffer, higher gives way more under a loud signal
// The NAM loader amp's advanced tone: where each of the three bands acts, and whether the bands go after the model (on) or in front of it.
inline constexpr const char* namBassHz = "nam_bass_hz";
inline constexpr const char* namMidHz = "nam_mid_hz";
inline constexpr const char* namMidQ = "nam_mid_q";
inline constexpr const char* namTrebleHz = "nam_treble_hz";
inline constexpr const char* namPost = "nam_eq_post";
inline constexpr const char* bias = "bias";    // output-tube bias, 5 = as drawn (amps with a bias supply)
inline constexpr const char* tube = "tube";    // output tube type: 0 = the amp's own, else one of tubeTypes (the amp's list may differ in order)
inline constexpr const char* tubeTypes[] = {"Stock", "EL34", "6L6GC", "6550"};
inline constexpr const char* noise = "noise";  // hiss and hum: Off / Low / Real
inline constexpr const char* wear = "wear";    // 0..10 tenths of wear
inline constexpr const char* unit = "unit";    // 0 = ideal parts, 1..9 = an individual unit
inline constexpr const char* compOn = "comp_on";            // compressor pedal
inline constexpr const char* compSustain = "comp_sustain";
inline constexpr const char* compBlend = "comp_blend";
inline constexpr const char* compTone = "comp_tone";
inline constexpr const char* compLevel = "comp_level";
inline constexpr const char* nmpOn = "nam_pedal_on";           // a NAM model of a pedal in front of the amp
inline constexpr const char* nmpDrive = "nam_pedal_drive";     // dB into the model
inline constexpr const char* nmpLevel = "nam_pedal_level";     // dB out of the model
inline constexpr const char* compModel = "comp_model";      // 0 Keeley circuit, 1 Dyna Comp, 2 FET, 3 Opto
inline constexpr const char* compFast = "comp_fast";        // the pedal's Attack switch: fast release
inline constexpr const char* tunerOn = "tuner_on";        // the chromatic tuner listens to the input
inline constexpr const char* tunerMute = "tuner_mute";    // and silences the output while it is on
inline constexpr const char* tunerRef = "tuner_ref";      // reference pitch of A4, 430..450 Hz
inline constexpr const char* tunerSens = "tuner_sens";      // the level (dBFS, rms) the input must reach for the tuner to read a note
inline constexpr const char* tunerTuning = "tuner_tuning";  // 0 chromatic, then the tunings of sas::kTunings
inline constexpr const char* irWidth = "ir_width";        // 0 = A and B blended in both ears, 10 = A on the left and B on the right
inline constexpr const char* doubleAmount = "double_amount";  // automatic double tracking: how much of the second take
inline constexpr const char* doubleTime = "double_time";      // its delay, 8..30 ms
inline constexpr const char* irBlend = "ir_blend";  // 0 = impulse response A only, 10 = B only
// The multi impulse loader (cabinet mode MULTI, first cabinet): eight impulses mixed with a cursor on a plane. Each parameter has the slot's number
// (1 to 8) after an underscore: multiId(mcLevel, 2) is "mc_lvl_3".
inline constexpr const char* mcLevel = "mc_lvl";   // dB, the impulse's own level
inline constexpr const char* mcSolo = "mc_solo";
inline constexpr const char* mcPolarity = "mc_pol";  // Auto / Normal / Inverted
inline constexpr const char* mcDelay = "mc_dly";   // ms, 0 .. 3
inline constexpr const char* mcHp = "mc_hp";       // Hz, 20 = off
inline constexpr const char* mcLp = "mc_lp";       // Hz, 20000 = off
inline constexpr const char* mcX = "mc_x";         // where the impulse sits on the plane, 0 .. 1
inline constexpr const char* mcY = "mc_y";
inline constexpr const char* mcCursorX = "mc_cx";  // the cursor
inline constexpr const char* mcCursorY = "mc_cy";
inline constexpr const char* mcSpread = "mc_spread";  // how far a point reaches, 0 .. 10
inline constexpr const char* mcAlign = "mc_align";    // line all the impulses up in phase with the first
inline juce::String multiId(const char* base, int slot) { return juce::String(base) + "_" + juce::String(slot + 1); }
inline constexpr const char* irAlign = "ir_align";  // put impulses A and B in phase (delay and polarity from their cross-correlation)
inline constexpr const char* speaker = "speaker";               // speaker dynamics amount, 0..10
inline constexpr const char* speakerIntense = "speaker_intense";  // stronger speaker dynamics
// The phaser (sas/phaser.h): in front of the amp or after it.
inline constexpr const char* phOn = "ph_on";
inline constexpr const char* phSpeed = "ph_speed";      // Hz
inline constexpr const char* phIntense = "ph_intense";  // with feedback
inline constexpr const char* phMix = "ph_mix";          // percent of the effect in the output (100 = as it is)
inline constexpr const char* phStereo = "ph_stereo";    // 0 = mono (both channels sweep together), 1 = stereo (the right one half a cycle apart)
inline constexpr const char* phPost = "ph_post";        // 0 = before the amp, 1 = after the amp (and the cabinet)
// The chorus (sas/chorus.h): two modes, before the amp or after it.
inline constexpr const char* chOn = "ch_on";
inline constexpr const char* chMode = "ch_mode";    // 0 = CE-2 (one voice), 1 = Juno (two voices)
inline constexpr const char* chRate = "ch_rate";    // Hz, CE-2
inline constexpr const char* chDepth = "ch_depth";  // percent, CE-2
inline constexpr const char* chJuno = "ch_juno";    // Juno button: I, II, I+II
inline constexpr const char* chMix = "ch_mix";      // percent of the effect in the output
inline constexpr const char* chStereo = "ch_stereo";  // 0 = mono, 1 = stereo (CE-2: the right channel sweeps the other way)
inline constexpr const char* chPost = "ch_post";    // 0 = before the amp, 1 = after the amp (and the cabinet)
// The vibe (sas/vibe.h): before the amp or after it.
inline constexpr const char* vbOn = "vb_on";
inline constexpr const char* vbSpeed = "vb_speed";          // Hz
inline constexpr const char* vbIntensity = "vb_intensity";  // percent
inline constexpr const char* vbVibrato = "vb_vibrato";      // false: chorus mode, true: vibrato mode
inline constexpr const char* vbMix = "vb_mix";              // percent of the effect in the output
inline constexpr const char* vbStereo = "vb_stereo";          // 0 = mono, 1 = stereo (the right lamp half a cycle apart)
inline constexpr const char* vbPost = "vb_post";            // 0 = before the amp, 1 = after the amp (and the cabinet)
// The tremolo and the flanger (sas/tremolo.h, sas/flanger.h): modules of the rack only, wherever the player puts them.
inline constexpr const char* trOn = "tr_on";
inline constexpr const char* trRate = "tr_rate";      // Hz
inline constexpr const char* trDepth = "tr_depth";    // percent
inline constexpr const char* trShape = "tr_shape";    // sine / triangle / square
inline constexpr const char* trStereo = "tr_stereo";  // auto-pan on a stereo pair
inline constexpr const char* flOn = "fl_on";
inline constexpr const char* flRate = "fl_rate";          // Hz
inline constexpr const char* flDepth = "fl_depth";        // percent
inline constexpr const char* flManual = "fl_manual";      // percent, centre of the sweep
inline constexpr const char* flFeedback = "fl_feedback";  // percent, -90 .. 90
// The tape echo (sas/tape.h): a module of the rack only.
inline constexpr const char* tpOn = "tape_on";
inline constexpr const char* tpTime = "tape_time";            // ms, the distance to the first head
inline constexpr const char* tpHeads = "tape_heads";          // which of the three playback heads are heard
inline constexpr const char* tpIntensity = "tape_intensity";  // percent, feedback (past 100 it swells and self-oscillates)
inline constexpr const char* tpMix = "tape_mix";              // percent
inline constexpr const char* tpTone = "tape_tone";            // Hz, the highs the loop carries
inline constexpr const char* tpWow = "tape_wow";              // percent
inline constexpr const char* tpFlutter = "tape_flutter";      // percent
inline constexpr const char* tpSat = "tape_sat";              // percent, the saturation of the tape
inline constexpr const char* tpStereo = "tape_stereo";        // 0 = mono, 1 = the heads spread across the picture
// The clean boost and the limiter (sas/boost.h, sas/limiter.h): modules of the rack only.
inline constexpr const char* bstOn = "bst_on";
inline constexpr const char* bstGain = "bst_gain";  // dB
inline constexpr const char* bstTone = "bst_tone";  // 0 .. 10, 5 is flat
inline constexpr const char* bstSoft = "bst_soft";  // soft clip
inline constexpr const char* lesOn = "les_on";
inline constexpr const char* lesSpeed = "les_speed";      // Stop / Slow / Fast
inline constexpr const char* lesDepth = "les_depth";      // 0 .. 10
inline constexpr const char* lesBalance = "les_balance";  // 0 .. 10, 5 even
inline constexpr const char* lesWidth = "les_width";      // 0 .. 10: the stereo image (7 by default)
inline constexpr const char* lesMix = "les_mix";          // percent
inline constexpr const char* spOn = "sp_on";
inline constexpr const char* spType = "sp_type";  // Short / Medium / Long
inline constexpr const char* spTone = "sp_tone";  // 0 .. 10
inline constexpr const char* spMix = "sp_mix";    // percent
inline constexpr const char* klnOn = "kln_on";
inline constexpr const char* klnGain = "kln_gain";      // 0 .. 10
inline constexpr const char* klnTreble = "kln_treble";  // 0 .. 10
inline constexpr const char* klnLevel = "kln_level";    // 0 .. 10
inline constexpr const char* acOn = "ac_on";
inline constexpr const char* acType = "ac_type";      // Dreadnought / Jumbo / Parlor / Piezo
inline constexpr const char* acBody = "ac_body";      // 0 .. 10
inline constexpr const char* acTop = "ac_top";        // 0 .. 10, 5 is flat
inline constexpr const char* acAir = "ac_air";        // 0 .. 10
inline constexpr const char* acSquash = "ac_squash";  // 0 .. 10
inline constexpr const char* acMix = "ac_mix";        // percent
inline constexpr const char* limOn = "lim_on";
inline constexpr const char* limGain = "lim_gain";        // dB pushed into the limiter
inline constexpr const char* limCeiling = "lim_ceiling";  // dB
inline constexpr const char* limRelease = "lim_release";  // ms
// The ten-band graphic EQ pedal (sas/ten_band_eq.h): a module of the rack only.
// The harmonizer (sas/harmonist.h): a module of the rack only.
inline constexpr const char* harOn = "har_on";
inline constexpr const char* harMode = "har_mode";      // Harmony / Pitch / Detune
inline constexpr const char* harKey = "har_key";        // C .. B
inline constexpr const char* harScale = "har_scale";    // Major / Minor / Harmonic minor / Dorian / Mixolydian
inline constexpr const char* harInt1 = "har_int1";      // scale steps (Harmony) or semitones (Pitch)
inline constexpr const char* harInt2 = "har_int2";
inline constexpr const char* harDetune = "har_detune";  // cents (Detune)
inline constexpr const char* harDirect = "har_direct";  // 0 .. 10
inline constexpr const char* harVoice1 = "har_voice1";
inline constexpr const char* dstOn = "dst_on";
inline constexpr const char* dstDrive = "dst_drive";  // 0 .. 10
inline constexpr const char* dstTone = "dst_tone";
inline constexpr const char* dstLevel = "dst_level";
inline constexpr const char* lyOn = "ly_on";
inline constexpr const char* lyMix = "ly_mix";              // 0 .. 10
inline constexpr const char* lyAttack = "ly_attack";        // 0 .. 10: how long a layer takes to fade in (0.02 s to 3 s)
inline constexpr const char* lyDecay = "ly_decay";          // 0 .. 10: how long it takes to fade out (0.3 s to 14 s)
inline constexpr const char* lyTrig = "ly_trig";            // 0 .. 10: the sensitivity of the automatic layers (0 = none)
inline constexpr const char* lyDiffusion = "ly_diffusion";  // 0 .. 10
inline constexpr const char* lySingle = "ly_single";        // one layer at a time
inline constexpr const char* lySub = "ly_sub";              // new layers an octave down
inline constexpr const char* lyHold = "ly_hold";            // a layer held by hand (the footswitch held down)
inline constexpr const char* lyStereo = "ly_stereo";
inline constexpr const char* bcOn = "bc_on";
inline constexpr const char* bcBits = "bc_bits";            // 1 .. 16
inline constexpr const char* bcRate = "bc_rate";            // Hz, the sample-and-hold rate
inline constexpr const char* bcAntiAlias = "bc_antialias";  // a low-pass in front of the hold
inline constexpr const char* bcTone = "bc_tone";            // Hz, the low-pass after the crusher
inline constexpr const char* bcDither = "bc_dither";        // percent
inline constexpr const char* bcJitter = "bc_jitter";        // percent
inline constexpr const char* bcMix = "bc_mix";              // percent
inline constexpr const char* bbdOn = "bbd_on";
inline constexpr const char* bbdTime = "bbd_time";          // ms
inline constexpr const char* bbdFeedback = "bbd_feedback";  // percent (past 100 it builds up and saturates)
inline constexpr const char* bbdMix = "bbd_mix";            // percent
inline constexpr const char* bbdTone = "bbd_tone";          // Hz, the most the loop carries
inline constexpr const char* bbdRate = "bbd_rate";          // Hz, the clock modulation
inline constexpr const char* bbdDepth = "bbd_depth";        // percent
inline constexpr const char* bbdGrit = "bbd_grit";          // percent, saturation and hiss
inline constexpr const char* bbdStereo = "bbd_stereo";
inline constexpr const char* harVoice2 = "har_voice2";
// The analog octaver (sas/octaver.h): a module of the rack only. Knobs are 0 .. 10.
inline constexpr const char* octOn = "oct_on";
inline constexpr const char* octDirect = "oct_direct";  // the guitar as it is, 10 = full
inline constexpr const char* octOct1 = "oct_oct1";      // one octave down
inline constexpr const char* octOct2 = "oct_oct2";      // two octaves down
inline constexpr const char* octTone = "oct_tone";      // how much of the square wave's buzz the octaves keep
inline constexpr const char* tenOn = "ten_on";
inline constexpr const char* tenBand[10] = {"ten_b1", "ten_b2", "ten_b3", "ten_b4", "ten_b5", "ten_b6", "ten_b7", "ten_b8", "ten_b9", "ten_b10"};  // 31.25 Hz .. 16 kHz, dB
inline constexpr const char* tenGain = "ten_gain";      // dB, in front of the filters
inline constexpr const char* tenVolume = "ten_volume";  // dB, at the output
// The fuzz (sas/fuzz.h): a module of the rack only.
inline constexpr const char* fzOn = "fz_on";
inline constexpr const char* fzType = "fz_type";    // Face / Muff / Octave
inline constexpr const char* fzFuzz = "fz_fuzz";    // 0 .. 10
inline constexpr const char* fzTone = "fz_tone";    // 0 .. 10
inline constexpr const char* fzBias = "fz_bias";    // 0 .. 10
inline constexpr const char* fzMix = "fz_mix";      // percent
inline constexpr const char* fzLevel = "fz_level";  // dB
// The wah (sas/wah.h): a module of the rack only.
inline constexpr const char* wahOn = "wah_on";
inline constexpr const char* wahFilter = "wah_filter";    // band-pass / low-pass / high-pass
inline constexpr const char* wahMode = "wah_mode";        // pedal / envelope / LFO
inline constexpr const char* wahPos = "wah_pos";          // percent, the pedal (automate it or map it to a controller)
inline constexpr const char* wahHeel = "wah_heel";        // Hz, the lowest centre frequency
inline constexpr const char* wahToe = "wah_toe";          // Hz, the highest
inline constexpr const char* wahQ = "wah_q";
inline constexpr const char* wahMix = "wah_mix";          // percent
inline constexpr const char* wahLevel = "wah_level";      // dB
inline constexpr const char* wahSens = "wah_sens";        // percent, envelope
inline constexpr const char* wahAttack = "wah_attack";    // ms, envelope
inline constexpr const char* wahRelease = "wah_release";  // ms, envelope
inline constexpr const char* wahDir = "wah_dir";          // envelope: up / down
inline constexpr const char* wahRate = "wah_rate";        // Hz, LFO
inline constexpr const char* wahStereo = "wah_stereo";    // 0 = mono, 1 = stereo
inline constexpr const char* flMix = "fl_mix";            // percent of the effect in the output
inline constexpr const char* flStereo = "fl_stereo";      // 0 = mono, 1 = stereo (the right channel a quarter of a cycle behind)
// Delay and reverb at the end of the chain (see sas/delay.h and sas/plate.h).
inline constexpr const char* dlyOn = "dly_on";
inline constexpr const char* dlyTime = "dly_time";      // ms, used when dlySync is Free
inline constexpr const char* dlySync = "dly_sync";      // Free / 1/4 / dotted 1/8 / 1/8 / 1/16 of the host tempo
inline constexpr const char* dlyFeedback = "dly_fb";    // percent
inline constexpr const char* dlyMix = "dly_mix";        // percent
inline constexpr const char* dlyTone = "dly_tone";      // Hz, low-pass in the repeats
inline constexpr const char* dlyPing = "dly_ping";
inline constexpr const char* dlyAnalog = "dly_analog";
inline constexpr const char* dlyStereo = "dly_stereo";  // 0 = mono (as it always was), 1 = stereo (the two ears hear different echoes)
inline constexpr const char* plOn = "pl_on";
inline constexpr const char* plHall = "pl_hall";        // plate (off) or hall (on)
inline constexpr const char* plDecay = "pl_decay";      // seconds
inline constexpr const char* plPre = "pl_pre";          // ms
inline constexpr const char* plTone = "pl_tone";        // Hz, high-cut in the tail
inline constexpr const char* plLow = "pl_low";          // Hz, high-pass on the wet signal
inline constexpr const char* plMix = "pl_mix";          // percent
inline constexpr const char* plMod = "pl_mod";          // percent
inline constexpr const char* plShimmer = "pl_shim";    // percent: the shifted tail fed back (0 = off)
inline constexpr const char* plStereo = "pl_stereo";  // 0 = mono (the same tail on both sides), 1 = stereo (as it always was)
inline constexpr const char* plShimmerInt = "pl_shimint";  // 0 = octave, 1 = octave and a fifth
}  // namespace ids

// Cabinet source. Order is saved in projects: append only.
enum class CabMode { Off = 0, Filter = 1, Ir = 2, Nam = 3, Multi = 4 };

class SasProcessor final : public juce::AudioProcessor, private juce::AudioProcessorValueTreeState::Listener, private juce::AsyncUpdater {
public:
    SasProcessor();
    ~SasProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Schematic Amp Sim"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    // Cabinet impulse response. Both are message-thread calls.
    // Two slots (A = 0, B = 1) that are mixed with the "ir_blend" parameter; with only one loaded it plays alone.
    static constexpr int kIrSlots = 2;
    // Every impulse call takes the cabinet too (0, or 1 for the second cabinet of a parallel).
    bool loadImpulseResponse(const juce::File& file, int slot = 0, int cabinet = 0);
    // The impulse responses carried inside the plugin (plugin/cabs): how many, their display names, and loading one into a slot.
    static int builtInImpulseResponseCount();
    static juce::String builtInImpulseResponseName(int index);
    bool loadBuiltInImpulseResponse(int index, int slot = 0, int cabinet = 0);
    // The Neural Amp Modeler loader amp ("NAM Loader"): the .nam model it runs. Message-thread calls. The model's bytes are kept in the project
    // state, so a project opens with its model on another machine. A model that fails to load leaves the previous one in place.
    bool loadNamModel(const juce::File& file);
    void clearNamModel();
    bool namModelLoaded() const { return namActive_.load() != nullptr; }
    juce::String namModelName() const;
    // Why the last load failed, or a warning about the loaded model (trained at another sample rate); empty when there is nothing to say.
    juce::String namModelMessage() const;
    // A Neural Amp Modeler model used as the cabinet ("NAM" in the Cabinet selector): captures of a speaker cabinet and microphone, run after
    // the amp and the speaker in place of the impulse responses. Same rules as the amp's model: message-thread calls, kept in the project state.
    bool loadNamCab(const juce::File& file);
    void clearNamCab();
    bool namCabLoaded() const { return namCabActive_.load() != nullptr; }
    juce::String namCabName() const;
    juce::String namCabMessage() const;
    // A Neural Amp Modeler model of a pedal (overdrive, boost, fuzz...) in front of the amp, behind the other pedals of the Mod page. Same rules as the amp's
    // model: message-thread calls, kept in the project state; it costs nothing while the switch is off.
    bool loadNamPedal(const juce::File& file, int instance = 0);
    void clearNamPedal(int instance = 0);
    bool namPedalLoaded(int instance = 0) const { return namPedals_[instance].active.load() != nullptr; }
    juce::String namPedalName(int instance = 0) const;
    juce::String namPedalMessage(int instance = 0) const;
    // Presets: the whole state (amp, knobs, effects, EQ, pitch, impulse responses) as a text file, so a standalone session can keep its settings.
    static juce::File presetFolder();
    bool savePreset(const juce::File& file);
    // A preset is loaded like a project (setStateInformation) but for the user slots: it never empties a slot it does not carry, and each user
    // amp it carries goes where My amps would put it: the slot that holds the same amp (same id), else the first free slot. The "amp" of each
    // lane that named a carried slot is moved to where it landed. With no slot for it (every slot in use), or when it cannot be read, it is
    // not loaded: `skipped` gets its name (noSlot) or why (unreadable), and a lane that named it keeps the amp it had before.
    struct PresetUserAmps {
        std::vector<std::string> noSlot;      // the names of the preset's user amps that found no free slot
        std::vector<std::string> unreadable;  // why each user amp of the preset that could not be read was not loaded
    };
    bool loadPreset(const juce::File& file, PresetUserAmps* skipped = nullptr);
    // One of the factory presets of the equaliser (EqPresets.h; 0 = flat): sets only the EQ parameters and switches the EQ on.
    void applyEqPreset(int index, int instance = 0);
    const sas::SpectrumFeed& spectrumFeed() const { return spectrumFeed_; }
    void applyDelayPreset(int index, int instance = 0);   // each effect has its own presets (plugin/FxPresets.h)
    void applyReverbPreset(int index, int instance = 0);
    void applyWahPreset(int index, int instance = 0);
    void applyFuzzPreset(int index, int instance = 0);
    void applyTapePreset(int index, int instance = 0);
    // The presets of the other modules (gate, compressor, overdrive, phaser, chorus, vibe, tremolo, flanger, pitch, boost, limiter): plugin/ModulePresets.h.
    void applyModulePreset(sas::ModuleType type, int index, int instance = 0);
    // A factory preset of the amp that the instance has selected (amp.json "presets", worked out with tools/amp_presets.cpp): knobs, channel, switches.
    void applyAmpPreset(int index, int instance = 0);
    // The user's presets of an amp: its knobs, channel, switches, condition (tubes, bias, sag, wear, unit) and the edits of its circuit (the values of the
    // components and the models of the tubes), kept as one small file per preset under presetFolder()/Amps/<amp id>/. Message thread.
    static juce::File ampPresetFolder(const std::string& ampId);
    juce::StringArray userAmpPresets(int instance = 0) const;  // the names, sorted
    bool saveUserAmpPreset(const juce::String& name, int instance = 0);
    bool applyUserAmpPreset(const juce::String& name, int instance = 0);
    bool deleteUserAmpPreset(const juce::String& name, int instance = 0);
    void setPartFactors(int amp, const std::map<std::string, double>& factors);  // the edits of the amp's circuit, all at once
    // The preset an amp comes up with when it is picked: Clean for the clean amps, Crunch for the crunch amps, Lead (the solo) for the high-gain amps; nothing for the others.
    void applyDefaultAmpPreset(int instance = 0);
    // Back to the amp's own (stock) power tubes: what choosing another amp does, so a tube picked for one amp does not follow the player to the next.
    void resetTubes(int instance = 0);
    void clearImpulseResponse(int slot = 0, int cabinet = 0);
    juce::String impulseResponseName(int slot = 0, int cabinet = 0) const;
    // What the "in phase" option did to the two impulses of a cabinet: valid when it is on and both are loaded.
    struct IrAlignInfo {
        bool valid = false, invertB = false;
        double delayAms = 0.0, delayBms = 0.0, correlation = 0.0;
    };
    IrAlignInfo irAlignInfo(int cabinet = 0) const;
    // Magnitude response of the loaded IR in dB (mean 0), log-spaced from 50 Hz to 10 kHz; empty when nothing is loaded.
    std::vector<float> impulseResponseCurve(int slot = 0, int cabinet = 0) const;

    // The multi impulse loader (cabinet mode MULTI of the first cabinet): eight slots, each an impulse with its own parameters (ids::multiId).
    static constexpr int kMultiSlots = sas::kMultiIrSlots;
    bool loadMultiImpulse(const juce::File& file, int slot);
    bool loadMultiImpulseFromMemory(const void* data, std::size_t size, const juce::String& name, int slot);
    void clearMultiImpulse(int slot);
    bool loadBuiltInMultiImpulse(int index, int slot);
    bool multiImpulseLoaded(int slot) const { return slot >= 0 && slot < kMultiSlots && multi_[slot].loaded.load(); }
    juce::String multiImpulseName(int slot) const;
    std::vector<float> multiImpulseCurve(int slot) const;
    // How much of each slot is heard now (0 .. 1), for the editor's plane; updated every block.
    // What "in phase" did to a slot (valid when it is on and at least two impulses are loaded).
    struct MultiAlignInfo {
        bool valid = false, flipped = false;
        double delayMs = 0.0;
    };
    MultiAlignInfo multiAlignInfo(int slot) const;
    float multiWeightShown(int slot) const { return slot >= 0 && slot < kMultiSlots ? multiShown_[slot].load() : 0.0f; }

    // Amps available in this build (see ampLayout: the 0.9.0 factory amps, the user slots, then the factory amps added later) and the one
    // the "amp" parameter selects. Message thread: a user slot's entry is only replaced there (see userPlay_).
    const std::vector<sas::AmpDef>& amps() const { return defs_; }
    // The user slots ("User amp 1" .. "User amp 8" in the "amp" choice list): each holds a recipe of the amp builder (project state).
    // setUserRecipe builds and validates it on a background thread; the slot plays the last version that passed (an empty slot, or one whose
    // first recipe failed, plays UserAmps::emptySlotDef). Message-thread calls.
    static constexpr int kUserSlots = UserAmps::kSlots;
    // Where the slots sit in the amp list, for good: right after the 33 factory amps of the 0.9.0 release. Projects and automation name an
    // amp by its index, so the slots never move; a factory amp added later goes AFTER them (docs/RELEASING.md, "The amp list").
    static constexpr int kUserSlotFirst = 33;
    // The amp list made from the factory amps (`factoryIds`: every one, in its `order`, as sas::embeddedAmpIds(true) gives them): the ids
    // in amps() order, "" for each user slot. First the amps of the 0.9.0 release (in the order of `factoryIds`), then the kUserSlots
    // slots, then every other factory amp. Throws when an amp of the 0.9.0 release is missing (its index would name another amp).
    static std::vector<std::string> ampLayout(const std::vector<std::string>& factoryIds);
    int userSlotFirst() const { return kUserSlotFirst; }  // index of "User amp 1" in amps()
    static bool isUserAmp(int amp) { return amp >= kUserSlotFirst && amp < kUserSlotFirst + kUserSlots; }
    // A slot that holds nothing: no recipe, and not one the project could not read (that one keeps its saved text: it is not free).
    bool userSlotFree(int slot) const { return !userAmps_->recipe(slot) && userAmps_->unreadableText(slot).empty(); }
    bool userSlotUnreadable(int slot) const { return !userAmps_->unreadableText(slot).empty(); }
    // "Remove from project" (the Builder page): the slot is emptied, its recipe and its edits with it (a library file is not touched).
    void removeUserAmp(int slot) { clearUserSlot(slot); }
    // `mode`: Reduced for the edits of the amp being worked on; Full for an amp about to be saved (see sas::ValidationMode).
    void setUserRecipe(int slot, const sas::AmpRecipe& r, sas::ValidationMode mode = sas::ValidationMode::Reduced);
    // Validates the slot's newest recipe (with its edits) on the Full grid, here and now (13 to 16 s for five gain pots: call it off the
    // message thread, or behind a progress note): Ready when it passes, Failed with the reasons when not, Empty when the slot holds no
    // recipe. It changes nothing: the slot keeps playing what it plays and keeps its status. Any thread.
    ::UserAmpStatus validateUserAmpFull(int slot) const { return userAmps_->validateFull(slot); }
    // The same check for a given recipe on the user amps' checking thread; `done` is called there (see UserAmps::checkFullAsync).
    void checkUserRecipeFull(const sas::AmpRecipe& r, std::function<void(::UserAmpStatus)> done, UserAmps::FullCheck check = {}) {
        userAmps_->checkFullAsync(r, std::move(done), std::move(check));
    }
    std::optional<sas::AmpRecipe> userRecipe(int slot) const { return userAmps_->recipe(slot); }
    using UserAmpStatus = ::UserAmpStatus;
    UserAmpStatus userAmpStatus(int slot) const { return userAmps_->status(slot); }
    // The Circuit page's drawings of the amp the slot plays.
    sas::AmpDrawings userAmpDrawings(int slot) const { return userAmps_->drawings(slot); }
    // Counts the amps put into the slot's entry of amps() (message thread): the editor shows the slot's amp again when it changes.
    unsigned userAmpRevision(int slot) const { return slot >= 0 && slot < kUserSlots ? userRevision_[std::size_t(slot)] : 0u; }
    // Puts the amps whose build finished into their slots (status Ready or Failed), and brings amps() up to date with what the slots play. The
    // async update does it as soon as a build finishes; a test, which has no message loop, calls it itself. Opening a project does not need
    // it: setStateInformation installs each slot's last passing amp before it returns.
    void takeFinishedUserAmps();
    int selectedAmpIndex(int instance = 0) const;
    // The amp whose circuits are processing audio right now (differs from the selection while a
    // new amp is being built).
    int runningAmpIndex(int instance = 0) const { return amps_[instance].activeAmp.load(); }

    // Peak level (linear, 0..1+) since the last call, for the editor's meters.
    // The circuit page's meters (sas::Chain::takeMeters): how many there are for the amp in use, and the largest value of each since the last call
    // (the swing divided by its full scale; 1 = at the clip level).
    static constexpr int kMaxMeters = 16;
    int meterCount() const { return meterCount_.load(); }
    float takeMeter(int i) { return i >= 0 && i < kMaxMeters ? meterMax_[i].exchange(0.0f) : 0.0f; }
    float takeInputPeak() { return inputPeak_.exchange(0.0f); }
    float takeOutputPeak() { return outputPeak_.exchange(0.0f); }
    // The highest input (before any gain) and output (after the output level) peaks since the last resetLevelMax(): the editor's "Auto" level
    // buttons play for a few seconds, then ask for the level that puts those peaks where they belong.
    float inputMax() const { return inputMax_.load(); }
    float outputMax() const { return outputMax_.load(); }
    void resetLevelMax() { inputMax_.store(0.0f); outputMax_.store(0.0f); }
    static constexpr float kAutoInputPeakDb = -10.0f;   // the loudest playing reaches -10 dBFS in front of the amp (what the amps are levelled for)
    static constexpr float kAutoOutputPeakDb = -6.0f;   // and leaves 6 dB of headroom at the output
    // The input level (dB) that brings a measured raw input peak (linear) to the target, within the knob's range; 0 when there was no signal.
    static float autoInputDb(float rawPeak);
    // The output level (dB) that brings a measured output peak (linear, measured with the output level `currentDb`) to the target.
    static float autoOutputDb(float currentDb, float outputPeak);
    float gateGain() const { return gateGain_.load(); }
    // The decimated input for the tuner (filled while the tuner is on); the editor runs the pitch detection on it.
    const sas::TunerFeed& tunerFeed() const { return tuner_; }
    // Average plate current of one output tube in mA (0 in the Lite / Eco modes).
    float idleMilliamps() const { return idleMa_.load(); }
    // The quality an amp is played in: the chosen one, but a user amp (the Amp Builder's) plays Lite and Eco in Normal (its Lite constants
    // are not fitted to it). The quality parameter keeps the choice.
    static sas::Quality playedQuality(sas::Quality chosen, bool userAmp) {
        return userAmp && (chosen == sas::Quality::Lite || chosen == sas::Quality::Eco) ? sas::Quality::Normal : chosen;
    }
    // The quality amp `instance` (0: lane A, 1: lane B) was last played in (for the tests).
    sas::Quality playedQuality(int instance) const { return static_cast<sas::Quality>(playedQuality_[instance & 1].load()); }
    // The physical condition (tube, wear, unit) the "tube", "wear" and "unit" parameters ask for.
    sas::Condition wantedCondition(int instance = 0, bool withParts = true) const;
    // The user's edits of the components of an amp's preamp (the circuit page): a factor on the value of a resistor or capacitor by its name in the
    // netlist (1 = as drawn). An edit builds the amp's circuits again off the audio thread, as another amp or a tube does. Message thread.
    // A user amp's edits live in its slot's recipe (AmpRecipe::partFactors, saved with it in the project): these read and write the NEWEST
    // recipe, and every change sets it again (setUserRecipe, Reduced validation; status Building). The slot plays the edits of its last
    // recipe that passed (playedPartFactors) until the new one passes; an edit that fails leaves the status Failed and the old amp playing.
    double partFactor(int amp, const std::string& name) const;
    void setPartFactor(int amp, const std::string& name, double factor);  // 1 removes the edit
    void clearPartFactors(int amp);
    int partEditCount(int amp) const;
    std::map<std::string, double> partFactors(int amp) const;
    // The edits the amp's circuits are built with: a factory amp's are its edits; a user amp's, those of its last recipe that passed.
    std::map<std::string, double> playedPartFactors(int amp) const;
    double playedPartFactor(int amp, const std::string& name) const;

    // The rack: the order of the modules (docs/MODULAR_RACK.md). A new instance starts with the amp and the cabinet.
    const sas::RackOrder& rackOrder() const { return rackOrder_; }
    const sas::Rack& rack() const { return rack_; }
    void setRackOrder(const sas::RackOrder& order);
    // Message thread. They build or retire the module, move it and publish the new order (the output ducks for a moment so nothing clicks).
    // addModule puts a new module at `insertAt` (-1: where it usually goes: pedals in front of the amp, the cabinet behind it, the time effects last)
    // and returns false when the type is at its limit or the rack is full.
    // `lane` 1 puts it in lane B (needs a parallel); -1 lets it join the lane of the module before it.
    bool addModule(sas::ModuleType type, int insertAt = -1, int lane = -1);
    // `lane` 1 asks for the second amp or cabinet of lane B (it needs a parallel); -1 the first one, put back after it was removed.
    bool canAdd(sas::ModuleType type, int lane = -1) const;
    bool inRack(sas::SlotRef slot) const { return indexInOrder(slot) >= 0; }
    bool removeModule(sas::SlotRef slot);
    // replaceModule puts a module of another type in the place of `slot` (same position and lane; the new one starts at its defaults and on, the old
    // one is retired). It refuses the fixed modules, the ends of a parallel, the same type and a type that is at its limit; canReplace says which.
    bool canReplace(sas::SlotRef slot, sas::ModuleType type) const;
    bool replaceModule(sas::SlotRef slot, sas::ModuleType type);
    bool moveModule(sas::SlotRef slot, int newIndex);
    // The parallel (docs/superpowers/specs/2026-11-03-parallel-paths-design.md): a splitter and a mixer with a second amp and cabinet in lane B.
    // addParallel puts the splitter in front of the amp (and the compressor and overdrive that sit next to it), lane B behind the cabinet, and the
    // mixer after that; removeParallel takes the two ends, lane B and everything in it away (lane A stays where it was, in series).
    bool hasParallel() const { return rackOrder_.splitterIndex() >= 0; }
    bool canAddParallel() const;
    bool addParallel();
    bool removeParallel();
    // Moves a module to a lane (0: A, 1: B) at a position of the order; only between the splitter and the mixer.
    bool moveModuleToLane(sas::SlotRef slot, int lane, int newIndex);
    // The amp of this instance has its circuits built and playing (the second one takes a moment after addParallel).
    bool ampBuilt(int instance) const { return amps_[instance].chain != nullptr; }

    juce::AudioProcessorValueTreeState apvts;

private:
    class ChainBuilder;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout(const std::vector<sas::AmpDef>& defs);
    static std::vector<sas::AmpDef> laidOutAmps();  // the amp list of ampLayout: the factory amps loaded, each user slot empty
    bool loadImpulseResponseFromMemory(const void* data, std::size_t size, const juce::String& name, int slot, int cabinet);
    bool loadNamFromMemory(const void* data, std::size_t size, const juce::String& name);
    bool loadNamCabFromMemory(const void* data, std::size_t size, const juce::String& name);
    bool loadNamPedalFromMemory(const void* data, std::size_t size, const juce::String& name, int instance);
    bool anyIrLoaded(int cabinet = 0) const { return cabs_[cabinet].ir[0].loaded.load() || cabs_[cabinet].ir[1].loaded.load(); }
    double cabValue(int cabinet, const char* id) const;  // a parameter of that cabinet
    sas::ChainSettings readSettings(bool irAvailable, int instance = 0);
    void swapInBuiltChain(int instance);
    double ampValue(int instance, const char* id) const;  // a parameter of the amp of that instance
    friend class CabinetModule;
    // The rack (docs/MODULAR_RACK.md).
    std::unique_ptr<sas::Module> makeModule(sas::ModuleType type, int instance);
    void syncRack(sas::Transition how);
    void insertEntry(int at, sas::SlotRef slot, int lane);
    void eraseEntry(int at);
    int indexInOrder(sas::SlotRef slot) const;
    void normalizeLanes();  // lane 1 only between the splitter and the mixer
    bool layoutOk() const;  // the rules of the parallel hold
    sas::AmpModule* ampModule(int instance = 0) const { return static_cast<sas::AmpModule*>(rack_.audioModule({sas::ModuleType::Amp, instance})); }
    double moduleParam(sas::SlotRef slot, const char* baseId) const;
    void applyModuleParams(const sas::RackOrder& order);
    // The cabinet's work: filter, NAM cabinet or impulse responses, double tracking (called by CabinetModule on the audio thread).
    void processCabinet(class CabinetModule& cab, float* l, float* r, std::size_t n);
    int wantedKey(int instance) const;
    // The key of a chain: amp (7 bits, up to kMaxAmps), tube (3), wear (4), unit (4), then the revision of the amp's component edits (13 bits).
    // (It was 5 bits for the amp: from the 33rd amp on, the key named amp 0 and the plugin built and played that one instead.)
    static constexpr int kAmpBits = 7, kMaxAmps = 1 << kAmpBits, kRevBits = 13;
    static int keyAmp(int key) { return key & (kMaxAmps - 1); }
    static sas::Condition keyCondition(int key) { return {(key >> kAmpBits) & 7, (key >> (kAmpBits + 3)) & 15, (key >> (kAmpBits + 7)) & 15}; }
    static int makeKey(int amp, const sas::Condition& c, int partsRev = 0) {
        return amp + kMaxAmps * (c.tube + 8 * (c.wear + 16 * c.unit)) + ((partsRev & ((1 << kRevBits) - 1)) << (kAmpBits + 11));
    }
    mutable juce::CriticalSection partsLock_;
    std::vector<std::map<std::string, double>> parts_;  // per amp of the list; guarded by partsLock_
    std::array<std::atomic<int>, kMaxAmps> partsRev_{};  // bumped with every edit, so the key of the amp changes
    void restoreParts(const juce::ValueTree& tree);


    // The amp list (ampLayout): what amps() shows (the editor reads it on the message thread without a lock).
    std::vector<sas::AmpDef> defs_;
    // A user slot's amp has two copies. userPlay_ (with the slot's ampParams_) is what is PLAYED: it is replaced under defsLock_ from any thread
    // (the message thread, or a host's thread in setStateInformation), the chain builder copies a def under it (ampDef) and the audio thread
    // only tries it (readSettings keeps the last settings for a block when it is taken). defs_[slot] is the editor's copy: only the message
    // thread writes it (syncUserAmpsForEditor), from userPlay_, right away when the install ran there, else on the next async update.
    std::array<sas::AmpDef, UserAmps::kSlots> userPlay_;
    std::atomic<unsigned> editorStale_{0};  // a bit per slot whose defs_ copy is behind userPlay_
    std::array<unsigned, UserAmps::kSlots> userRevision_{};  // bumped (message thread) each time a slot's defs_ copy is replaced
    void syncUserAmpsForEditor();
    mutable juce::CriticalSection defsLock_;
    sas::AmpDef ampDef(int amp) const;  // a copy of what plays, under defsLock_ (any thread but the audio thread)
    std::unique_ptr<UserAmps> userAmps_;
    // Installs the slot's amp (any thread but the audio thread). With `generation`, only while the slot is still at it (a finished build that
    // a restore has overtaken is dropped); false when dropped.
    bool installUserAmp(int slot, sas::AmpDef def, const std::map<std::string, double>& partFactors, std::optional<std::uint64_t> generation = {});
    void clearUserSlot(int slot);
    // Sets what the amp's circuits are built with (parts_) and bumps its revision; false when nothing changed.
    bool setPlayedParts(int amp, const std::map<std::string, double>& factors);
    // A user amp's edits: its slot's newest recipe gets `factors` and is set again (Reduced validation). An empty slot starts from the
    // default recipe it plays; an unreadable slot is left alone.
    void setUserPartFactors(int slot, const std::map<std::string, double>& factors);
    void restoreUserAmps(const juce::ValueTree& tree);
    // A SLOT node of a state, read: what restoreUserAmps and placePresetUserAmps put into a slot. `problem` is set when it cannot be used.
    struct SlotRead {
        std::optional<UserAmps::Passing> passing;
        std::optional<sas::AmpRecipe> newest;
        std::optional<sas::AmpDef> def;  // buildPassed's amp for `passing`
        std::string problem;
    };
    static SlotRead readUserSlot(const juce::ValueTree& slot, int s);
    void putUserSlot(int s, SlotRead read);  // into slot s, unless it holds the same already
    // The user slots of a preset (loadPreset): each carried slot placed as My amps would; returns per slot of the preset where it went (-1:
    // not loaded, or not carried).
    std::array<int, UserAmps::kSlots> placePresetUserAmps(const juce::ValueTree& tree, PresetUserAmps* skipped);
    void restoreState(const void* data, int size, bool preset, PresetUserAmps* skipped);
    void restoreLaneBGainPots(const juce::XmlElement& saved);  // a project older than clean_gain__2, gain4__2, gain5__2

    // Per amp: the APVTS value behind each preamp knob (nullptr = the knob's default) and presence.
    struct AmpParams {
        std::vector<std::atomic<float>*> knobs;
        std::vector<std::atomic<float>*> powerKnobs;
        std::atomic<float>* presence = nullptr;
        std::atomic<float>* vibSpeed = nullptr;
    };
    std::array<std::vector<AmpParams>, 2> ampParams_;  // per instance of the amp, then per amp of the list; a user slot's under defsLock_
    AmpParams makeAmpParams(const sas::AmpDef& def, int instance);

    // One per amp of the rack (the second plays only while there is a parallel): the circuits being played, and the next ones, which are built off
    // the audio thread and swapped in between blocks.
    struct AmpRunner {
        std::unique_ptr<sas::Chain> chain;
        std::atomic<int> activeAmp{0};  // the amp the chain was built for (written by the audio thread)
        std::atomic<int> activeKey{0};  // amp + condition the chain was built for; -1: nothing built yet
        std::atomic<int> requestedKey{-1}, readyKey{-1};
        std::atomic<sas::Chain*> ready{nullptr}, retired{nullptr};
        std::unique_ptr<ChainBuilder> builder;
    };
    AmpRunner amps_[2];
    double sampleRate_ = 0.0;
    int latencyReported_ = -1;

    // Loads the impulses of a cabinet into their convolutions: as they are, or lined up with each other when "in phase" is on. Message thread.
    void applyImpulseResponses(int cabinet);
    void parameterChanged(const juce::String& id, float) override;
    int convBlock_ = 1024;  // the largest block the convolutions were prepared for (the host's, as a power of two)
    void handleAsyncUpdate() override;
    std::atomic<bool> alignDirty_[2]{false, false};
    std::atomic<unsigned> multiDirty_{0};  // slots whose polarity, delay or filters changed: baked again on the message thread

    struct IrSlot {
        juce::dsp::Convolution conv{juce::dsp::Convolution::NonUniform{512}};
        juce::dsp::Convolution convR{juce::dsp::Convolution::NonUniform{512}};  // the same impulse for the right channel, used only while a stereo pair comes in
        std::atomic<bool> loaded{false};
        juce::MemoryBlock bytes;      // the file as loaded, kept for the project state
        juce::String name;
        std::vector<float> curve;     // magnitude response for the editor
        juce::AudioBuffer<float> mono;  // the impulse as decoded and levelled (one channel), kept to line it up with the other one
        double rate = 0.0;
    };
    // What one cabinet owns: its two impulse slots, the blend state and the double tracking, and what processBlock tells its module each block.
    struct CabBank {
        IrSlot ir[kIrSlots];
        bool irWasActive = false;
        float blendGainA = 1.0f, blendGainB = 0.0f;  // the gains in force at the end of the last block (ramped to the new ones)
        float widthNow = 0.0f;                       // the A / B width in force at the end of the last block
        IrAlignInfo alignInfo;                       // guarded by irLock_
        sas::StereoDouble dbl;
        sas::NamModel* namNow = nullptr;             // the NAM cabinet this block (only the first cabinet has one)
        sas::NamModel* namNowR = nullptr;            // its twin for the right channel of a stereo pair
        bool irActiveNow = false, aLoaded = false, bLoaded = false, wasOn = true;
    };
    CabBank cabs_[2];
    // The multi impulse loader's slots and what the audio thread keeps between blocks.
    IrSlot multi_[kMultiSlots];
    // The multi loader's parameters, found once (the audio thread reads them by pointer).
    std::atomic<float>* mcLevelP_[kMultiSlots] = {};
    std::atomic<float>* mcSoloP_[kMultiSlots] = {};
    std::atomic<float>* mcPolP_[kMultiSlots] = {};
    std::atomic<float>* mcDelayP_[kMultiSlots] = {};
    std::atomic<float>* mcHpP_[kMultiSlots] = {};
    std::atomic<float>* mcLpP_[kMultiSlots] = {};
    std::atomic<float>* mcXP_[kMultiSlots] = {};
    std::atomic<float>* mcYP_[kMultiSlots] = {};
    std::atomic<float>*mcCursorXP_ = nullptr, *mcCursorYP_ = nullptr, *mcSpreadP_ = nullptr, *mcAlignP_ = nullptr;
    int multiExtra_[kMultiSlots] = {};      // what "in phase" adds to each slot (message thread): samples of delay and polarity
    bool multiFlip_[kMultiSlots] = {};
    int multiCommonLead_ = 0;  // with "in phase": the silence in front that all the impulses share, taken off every one
    MultiAlignInfo multiAlignShown_[kMultiSlots];  // guarded by irLock_
    std::atomic<bool> multiAlignDirty_{false};
    void refreshMulti(int slot);  // bakes one slot, or all of them when "in phase" is on (or slot is -1)
    void recomputeMultiAlign();
    float multiGainNow_[kMultiSlots] = {};
    bool multiRunning_[kMultiSlots] = {};
    std::atomic<float> multiShown_[kMultiSlots];
    bool multiActiveNow_ = false;
    bool multiWasActive_ = false;
    std::vector<float> multiAcc_, multiAccR_;
    void bakeMulti(int slot);
    bool anyMultiLoaded() const;
    void processMulti(float* m, float* mR, bool pair, std::size_t n);
    std::vector<float> mono2_, mono3_, monoR_;  // the second IR's signal (and the right channel's), and the right channel (scratch, shared by the cabinets: they run one after another)
    int firstCab_ = 0;                  // the built-in impulse a new cabinet opens with
    mutable juce::CriticalSection irLock_;  // guards the slots' bytes / name / curve (message thread vs state calls)

    // The NAM model: owned here, handed to the chain as a plain pointer (namActive_). The model before the current one is kept for one more
    // load so the audio thread, which may still be inside it, never sees it freed.
    std::shared_ptr<sas::NamModel> nam_, namPrev_;
    std::atomic<sas::NamModel*> namActive_{nullptr};
    juce::MemoryBlock namBytes_;
    juce::String namName_, namMessage_;
    double namRate_ = 0.0;
    mutable juce::CriticalSection namLock_;
    // The NAM cabinet, the same way.
    std::shared_ptr<sas::NamModel> namCab_, namCabPrev_;
    std::atomic<sas::NamModel*> namCabActive_{nullptr};
    std::shared_ptr<sas::NamModel> namCabR_, namCabPrevR_;  // a second copy of the model for the right channel (a model remembers its past, so a pair needs two)
    std::atomic<sas::NamModel*> namCabActiveR_{nullptr};
    juce::MemoryBlock namCabBytes_;
    juce::String namCabName_, namCabMessage_;
    double namCabRate_ = 0.0;
    bool namCabWasActive_ = false;
    // The NAM pedals (one per instance of the module), the same way. The module ramps the gains over each block.
    struct NamPedalSlot {
        std::shared_ptr<sas::NamModel> model, prev;
        std::atomic<sas::NamModel*> active{nullptr};
        juce::MemoryBlock bytes;
        juce::String name, message;
        double rate = 0.0;
    };
    static constexpr int kNamPedalSlots = 2;
    NamPedalSlot namPedals_[kNamPedalSlots];

    sas::Rack rack_;
    sas::RackOrder rackOrder_;
    std::array<std::array<std::vector<std::atomic<float>*>, sas::Rack::kMaxInstances>, sas::kModuleTypeCount> modParams_;
    // What the cabinet module needs this block (set by processBlock).
    sas::SpectrumFeed spectrumFeed_;  // the output, for the picture of what is sounding on the EQ page
    sas::TunerFeed tuner_;
    std::atomic<float> meterMax_[kMaxMeters] = {};
    std::atomic<int> meterCount_{0};
    std::atomic<float> inputPeak_{0.0f}, outputPeak_{0.0f}, inputMax_{0.0f}, outputMax_{0.0f}, gateGain_{1.0f}, idleMa_{0.0f};
    std::array<std::atomic<int>, 2> playedQuality_{};  // see playedQuality(int)
    std::vector<float> mono_;
    sas::ChainSettings settings_, settingsB_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SasProcessor)
};
