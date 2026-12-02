#pragma once
// The amp builder: turns a recipe (an ordered list of catalogue blocks) into amp.json text and the netlists it names, loaded like any
// factory amp through loadAmpDef (see docs/superpowers/specs/2026-11-30-amp-builder-design.md).
//
// How a fragment (BlockVariantDef::fragment / inputLoad) is written:
//  - `$name` is replaced by `<instance>_name` (parts and the block's own nodes: `R $R1 in $p 100k` -> `G2_R1`, node `G2_p`). Anything
//    without `$` is left as written: the ports, "0" and "x", and the fixed names a power section shares between its blocks (VHT, VBIAS,
//    the transformer tap the feedback resistor hangs on...).
//  - The ports are whole tokens equal to the variant's `in` / `out`. The first preamp block's in becomes "in" (the guitar's source
//    resistor), the last preamp block's out becomes "y" (the preamp output), the first block of the power section's in becomes "pin"
//    (driven by VAUDIO), the power block's out keeps its name (power.output_node). Between two blocks, n's out and n+1's in become the
//    one node `<instance n+1>_<in of n+1>`.
//  - Comment lines `*@knob {json}` give the pot of each knob role the variant lists, in amp.json form plus "role":
//      *@knob {"role":"gain","default":0.6,"pot":{"type":"wiper","top":"$VR1T","bottom":"$VR1B","total":1e6,"taper":"log"}}
//    and for "presence" the amp.json "power.presence" object: *@knob {"role":"presence","resistor":"$VR6","scale":5000,"min_ohms":50,"default":0.5}
//  - `*@power {json}` (pi and power blocks): keys merged into amp.json "power" (ht_source, ht_node, load_resistor, nfb_resistor, bias,
//    tubes, supply, ...). The builder fills netlist, tolerance, input_source (VAUDIO), rail_node (x) and output_node.
//  - The probe of a gain block is the plate of its first `T` line.
//  - inputLoad: the linear load the block puts on the node before it, its `$` names prefixed with the block's own instance (write the
//    same `$` names as the fragment, so a component edit reaches the copy too) and its `in` port at that node. It is repeated at the end
//    of the stage before a cut, and at "y" for the first block of the power section.

#include <map>
#include <string>
#include <vector>

#include "sas/amp_blocks.h"
#include "sas/amp_def.h"

namespace sas {

struct BlockInstance {
    std::string instance, kind, variant;  // instance: "G1", "G2", "I1", "S1" ... never reused in a recipe
    int version = 1;
    // Gain blocks only: the stage's gain pot is not a knob but two fixed resistors (`<instance>_RFT` above the wiper, `<instance>_RFB`
    // below it) at the pot's default position, valued with the engine's taper (sas/preamp.h potTaper), as the pot plays there. The stage
    // takes no knob slot (the next stage with a knob takes it). A recipe file writes "fixedGain": true only for such a stage.
    bool fixedGain = false;
};

struct AmpRecipe {
    std::string id, name, colour;                // id: UUID text; colour: "#rrggbb"
    std::vector<BlockInstance> blocks;           // order = signal order
    std::map<std::string, double> partFactors;   // component edits by prefixed part name
    int nextInstance = 1;                        // counter for new instance ids
};

struct AmpBuildResult {
    bool ok = false;
    std::string error;
    std::string ampJson;
    std::map<std::string, std::string> files;    // preamp.net, stage2.net ..., poweramp.net
    std::vector<std::string> partNames;          // every R/C name in the netlists, prefixed (the fixed input parts as they are; not the repeated loads)
};

// Takes the block `instance` out of the recipe with its component edits (the partFactors whose key starts with "<instance>_", and its
// tubes' "T:<instance>_..."); the other blocks' edits stay. Every change that drops a block goes through here. False when the recipe has
// no such block (nothing changes).
bool removeBlock(AmpRecipe& recipe, const std::string& instance);

// Drops the component edits of block `instance` (its partFactors "<instance>_..." and "T:<instance>_...") whose part or tube the built amp
// `built` (the recipe as it is now) no longer has, e.g. the pot sections <instance>_VRT / _VRB once the stage is fixed, or its fixed
// resistors once it is on a knob again. The edits of the other blocks, and those whose part is still there, stay.
void dropVanishedEdits(AmpRecipe& recipe, const std::string& instance, const AmpBuildResult& built);

// Preamp blocks are cut into stages after every gain block (unless `monolithic`: one preamp netlist, the reference for tests); the pi and
// power blocks are the power amp's netlist. ok == false with a reason in `error` for a recipe that cannot be built.
AmpBuildResult buildAmp(const AmpRecipe& recipe, const BlockCatalogue& catalogue, bool monolithic = false);

// The plugin knob slots a built amp's gain pots play on, in signal order: the first gain pot on "volume", the second on "volume2" and so
// on (a fixed stage has none and takes no slot). A recipe with more gain pots than slots is refused, and so is one with more than five
// gain stages, fixed or not. amp.json, the drawings and the validation's gain grid all take them from here.
const std::vector<std::string>& builtGainSlots();

// loadAmpDef(result.ampJson, reader over result.files); throws std::runtime_error on a failed build.
AmpDef loadBuiltAmp(const AmpBuildResult& result);

// The Circuit page's two drawings of a built amp (the face's circuit.svg and circuit_power.svg), from the blocks' tiles.
struct AmpDrawings {
    std::string preampSvg, powerSvg;
};

// Each tile's `$` placeholders become what plugin/CircuitPage.cpp reads (see the comment above buildDrawings in amp_builder.cpp): part
// and value anchor names as the builder renames them (`@R:$RA` -> `@R:G2_RA`), the stage of each wire and glow (the probe labels of the
// built amp: INPUT, V<n> for the n-th gain block, OUT after the last one; PHASE, POWER, SPEAKER in the power amp), the tubes, and the
// knobs on the slots the builder gives them (pot_volume ... pot_gain5 for the gain pots, see builtGainSlots; pot_bass...; a fixed stage
// draws its two resistors <instance>_RFT / _RFB with their values where its knob would be, and has no pot_). The preamp
// tiles go left to right behind the input jack, in rows of at most 1320 joined by a return wire, the last one ending in the arrow to the
// power amp; the phase inverter and the power block likewise, ending at the speaker. Throws std::runtime_error for a block the catalogue
// lacks or more gain pots than builtGainSlots.
AmpDrawings buildDrawings(const AmpRecipe& recipe, const BlockCatalogue& catalogue);

}  // namespace sas
