#pragma once
// Validation and level matching of an amp (a built one, or a factory one: the same check). See
// docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Validation and level".
//
// validateAmp runs the amp's full circuits as the chain's Normal quality does (2x oversampled, triode tables) at its NORMAL knob
// positions: the knob defaults, and a grid of every gain pot at 0.2 / 0.5 / 0.8 (every combination) with the tone knobs (bass, middle,
// treble) and every knob whose name holds "master" at 0.5, the others at their defaults. Jack 0 and every selector at position 0. It checks:
//  - the DC operating point of every netlist converges;
//  - 2 s of silence at the defaults stay under a noise floor at the speaker; and after a kick (a burst of the hot signal) with every gain
//    pot at 0.8, what is left over that floor dies away (no squeal, no motorboating: a reverb tail decays, a squeal holds or grows);
//  - a hot input (a 0.3 V 220 Hz sine) at every grid position runs with zero Newton failures (and so does everything else it plays);
//  - every gain stage's plate (a triode whose plate is not a supply node) idles inside 5..95 % of the preamp rail;
//  - the amp is not too quiet: its hum at the defaults, lifted by the trim it needs, stays under a floor, and the trim stays under +60 dB
//    (a backstop against dead amps) ("too quiet for its hum: use a hotter gain stage or a long-tail inverter").
// Each failure adds a reason in plain English that names the stage. It also measures:
//  - the level: the output at the reference input of tests/test_chain.cpp's loudness test gives `outputDb`, the trim that puts the amp at
//    the factory reference;
//  - the probes' full scales from a hot run, as the [.calibrate] test and tools/gen_circuits.py --calibrate do.
//
// Pure: no global state, no files; the def is not modified. Cost: about 5.4 s of audio through the full circuits plus 0.19 s per grid
// position (3, 9, 27, 81 or 243). Measured (Release, one thread): 0.6 to 1.2 s for built amps of one or two gain pots, 4.3 to 5.2 s for
// four, 12.6 to 16 s for five (2026-12-01, one recipe per stack), 1.4 to 8 s for the factory amps.

#include <string>
#include <vector>

#include "sas/amp_def.h"

namespace sas {

struct ValidationResult {
    bool ok = false;
    std::vector<std::string> reasons;     // why it failed, one line each; empty when ok
    double outputDb = 0;                  // the trim (amp.json output_db) that puts the amp at the factory reference
    std::vector<double> probeFullScales;  // one per def.probes, in order
};

// `knobGainNames`: the names of the amp's gain pots (a built amp: builtGainSlots(), sas/amp_builder.h); names the
// def does not have are ignored.
ValidationResult validateAmp(const AmpDef& def, const std::vector<std::string>& knobGainNames);
// Sets def.outputDb and each probe's full scale from the result.
void applyValidation(AmpDef& def, const ValidationResult& result);

}  // namespace sas
