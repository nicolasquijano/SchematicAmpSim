#pragma once
// Validation and level matching of an amp (a built one, or a factory one: the same check). See
// docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Validation and level".
//
// validateAmp runs the amp's full circuits as the chain's Normal quality does (2x oversampled, triode tables) at its NORMAL knob
// positions: the knob defaults, and a grid of the gain pots at 0.2 / 0.5 / 0.8 (every combination in the Full mode, fewer in the Reduced
// one: see ValidationMode) with the tone knobs (bass, middle,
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
// four, 12.6 to 16 s for five (2026-12-01, one recipe per stack), 1.4 to 8 s for the factory amps. The grid runs over the gain pots the
// amp has: five gain stages with one knob (the others fixed, BlockInstance::fixedGain) took 1.3 s against 12.3 s with five (2026-12-02).

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "sas/amp_def.h"

namespace sas {

struct ValidationResult {
    bool ok = false;
    std::vector<std::string> reasons;     // why it failed, one line each; empty when ok
    double outputDb = 0;                  // the trim (amp.json output_db) that puts the amp at the factory reference
    std::vector<double> probeFullScales;  // one per def.probes, in order
    std::size_t gridPositions = 0;        // how many gain grid positions the hot signal ran at (validationGridPositions)
    bool stopped = false;                 // `stop` said so before the end: not ok, and nothing measured is meaningful
};

// The gain grid of step 4 (the hot signal at each position; every other check is the same in both modes):
//  - Full: every combination of the gain pots at 0.2 / 0.5 / 0.8 (3^n positions: 243 for five pots, 13 to 16 s). What an amp saved to
//    the library must pass.
//  - Reduced: every pot at 0.5; each pot alone at 0.2 and at 0.8 with the others at 0.5; all at 0.2; all at 0.8 (2n + 3 positions for
//    n >= 2 pots: 13 for five, 3 for one). For the edits of a user amp while it is being worked on (every component edit, every block
//    change). An amp can pass Reduced and fail Full (a corner of the grid Reduced does not visit): the Full run reports it.
enum class ValidationMode { Reduced, Full };

// How many grid positions validateAmp runs for `gainPots` gain pots in `mode` (each one once).
std::size_t validationGridPositions(std::size_t gainPots, ValidationMode mode);

// `knobGainNames`: the names of the amp's gain pots (a built amp: builtGainSlots(), sas/amp_builder.h); names the
// def does not have are ignored. `stop` (any thread may make it true) is asked every thousand samples or so: once it
// says true, validateAmp returns within a fraction of a second with `stopped` (a teardown need not wait for a validation of 16 s).
ValidationResult validateAmp(const AmpDef& def, const std::vector<std::string>& knobGainNames, ValidationMode mode = ValidationMode::Full,
                             const std::function<bool()>& stop = {});
// Sets def.outputDb and each probe's full scale from the result.
void applyValidation(AmpDef& def, const ValidationResult& result);

}  // namespace sas
