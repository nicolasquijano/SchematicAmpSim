#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

#include "sas/amp.h"
#include "sas/amp_builder.h"
#include "sas/amp_validate.h"
#include "sas/netlist.h"
#include "sas/poweramp.h"
#include "sas/preamp.h"

using namespace sas;

namespace {

// Stub variants taken from the JCM800 2203 (amps/jcm800_2203): small, but a real circuit, so the built amp also runs.
BlockVariantDef variant(const std::string& kind, const std::string& id, std::vector<std::string> knobs, double milliamps,
                        const std::string& fragment, const std::string& inputLoad, const std::string& in = "in", const std::string& out = "out") {
    BlockVariantDef v;
    v.kind = kind;
    v.id = id;
    v.label = id;
    v.in = in;
    v.out = out;
    for (auto& k : knobs) v.knobs.push_back({k});
    v.supplyMilliamps = milliamps;
    v.fragment = fragment;
    v.inputLoad = inputLoad;
    v.tileSvg = "<svg/>";
    return v;
}

BlockCatalogue stubCatalogue() {
    BlockCatalogue c;
    c.add(variant("input", "high", {}, 0,
                  "R $R2 in 0 1M\n"
                  "R $R3 in out 68k\n",
                  ""));
    // V1A of the 2203 with its coupling cap into a gain pot; the pot's wiper is the output.
    c.add(variant("gain", "normal", {"gain"}, 1.0,
                  "*@knob {\"role\":\"gain\",\"default\":0.6,\"pot\":{\"type\":\"wiper\",\"top\":\"$VRT\",\"bottom\":\"$VRB\",\"total\":1e6,\"taper\":\"log\"}}\n"
                  "C $CIN in 0 100p\n"
                  "T $V in $p $k 12AX7\n"
                  "R $RP x $p 100k\n"
                  "R $RK $k 0 2.7k\n"
                  "C $CK $k 0 0.68u\n"
                  "C $CC $p $c 0.022u\n"
                  "R $VRT $c out 1\n"
                  "R $VRB out 0 1\n",
                  "C $CIN in 0 100p\n"));
    c.add(variant("stack", "marshall", {"treble", "bass", "middle"}, 0,
                  "*@knob {\"role\":\"treble\",\"default\":0.6,\"pot\":{\"type\":\"wiper\",\"top\":\"$VR3T\",\"bottom\":\"$VR3B\",\"total\":220e3,\"taper\":\"linear\"}}\n"
                  "*@knob {\"role\":\"bass\",\"default\":0.5,\"pot\":{\"type\":\"variable\",\"resistor\":\"$VR5\",\"total\":1e6,\"taper\":\"log\"}}\n"
                  "*@knob {\"role\":\"middle\",\"default\":0.5,\"pot\":{\"type\":\"wiper\",\"top\":\"$VR4T\",\"bottom\":\"$VR4B\",\"total\":22e3,\"taper\":\"linear\"}}\n"
                  "R $R15 in $m 33k\n"
                  "C $C10 in $t 470p\n"
                  "R $VR3T $t out 1\n"
                  "R $VR3B out $n1 1\n"
                  "C $C11 $m $n1 0.022u\n"
                  "R $VR5 $n1 $n2 1\n"
                  "R $VR4T $n2 $wm 1\n"
                  "R $VR4B $wm 0 1\n"
                  "C $C12 $m $wm 0.022u\n",
                  "R $R15 in $m 33k\n"
                  "C $C12 $m 0 0.022u\n"));
    c.add(variant("master", "volume", {"master"}, 0,
                  "*@knob {\"role\":\"master\",\"default\":0.5,\"pot\":{\"type\":\"wiper\",\"top\":\"$VR2T\",\"bottom\":\"$VR2B\",\"total\":1e6,\"taper\":\"log\"}}\n"
                  "R $VR2T in out 1\n"
                  "R $VR2B out 0 1\n",
                  ""));
    // The 2203's long-tailed pair with the feedback and presence network; `bk` is the power block's transformer tap.
    c.add(variant("pi", "longtail", {"presence"}, 0,
                  "*@knob {\"role\":\"presence\",\"resistor\":\"$VR6\",\"scale\":5000,\"min_ohms\":50,\"default\":0.5}\n"
                  "*@power {\"nfb_resistor\":\"$R22\"}\n"
                  "C $C9 in $ga 0.022u\n"
                  "R $R17 $ga $f1 1M\n"
                  "R $R16 $kc $f1 470\n"
                  "R $R19 $f1 $gb 1M\n"
                  "C $C15 $gb $f2 0.1u\n"
                  "R $R20 $f1 $f2 10k\n"
                  "R $R23 $f2 0 4.7k\n"
                  "T $V3A $ga $pa $kc 12AX7\n"
                  "T $V3B $gb $pb $kc 12AX7\n"
                  "R $R18 x $pa 82k\n"
                  "R $R21 x $pb 100k\n"
                  "C $C14 $pa out 0.022u\n"
                  "C $C16 $pb db 0.022u\n"
                  "C $C18 out db 47p\n"
                  "C $C17 $f2 $pr 0.1u\n"
                  "R $VR6 $pr 0 5k\n"
                  "R $R22 bk $f2 100k\n",
                  "R $R17 in 0 1M\n"));
    c.add(variant("power", "el34x4", {}, 0,
                  "*@power {\"ht_source\":\"VHT\",\"ht_node\":\"a\",\"load_resistor\":\"$RLOAD\","
                  "\"bias\":{\"source\":\"VBIAS\",\"idle_resistors\":[\"$DCR_PT\",\"$DCR_PB\"],\"tubes_per_half\":2},"
                  "\"tubes\":[{\"name\":\"EL34\",\"model\":\"EL34\",\"pmax_w\":25.0,\"bias_scale\":1.0}]}\n"
                  "S VHT a 1 490\n"
                  "S VBIAS $nb 54k -93.6\n"
                  "R $R24 in $bias 220k\n"
                  "R $R25 $bias db 220k\n"
                  "C $C19 $bias 0 10u\n"
                  "R $R27 $bias $nb 15k\n"
                  "R $R26 $bias $rv 47k\n"
                  "R $RV1 $rv 0 11k\n"
                  "C $C20 $nb 0 10u\n"
                  "R $R31 in $g45 2.8k\n"
                  "R $R32 db $g67 2.8k\n"
                  "P $V4 $g45 $pt $s45 0 EL34 2\n"
                  "P $V5 $g67 $pbm $s67 0 EL34 2\n"
                  "R $R35 $sb $s45 500\n"
                  "R $R36 $sb $s67 500\n"
                  "R $DCR_PT $pt $npt 40\n"
                  "R $DCR_PB $pbm $npb 40\n"
                  ".param n16 = 2*1/sqrt(1900/16)\n"
                  ".xfmr $OT L=3.5 SAT=4.7\n"
                  "  W $npt a 1 pri\n"
                  "  W a $npb 1 pri\n"
                  "  W t16 $t8 0.2929*n16 sec\n"
                  "  W $t8 bk 0.2071*n16 sec\n"
                  "  W bk 0 0.5*n16 sec\n"
                  "  K pri pri 0.9998\n"
                  "  K pri sec 0.9993\n"
                  "  K sec sec 0.9998\n"
                  ".end\n"
                  "R $RLOAD t16 0 16\n"
                  "R $T3 a $sb 100\n"
                  "C $C22 $sb 0 100u\n"
                  "R $R29 $sb x 10k\n"
                  "C $C21X x 0 50u\n"
                  "R $RPREAMP x 0 56k\n",
                  "", "in", "t16"));
    return c;
}

AmpRecipe twoStageRecipe() {
    AmpRecipe r;
    r.id = "6f1c2d4e-0000-4000-8000-000000000001";
    r.name = "Test amp";
    r.colour = "#c08040";
    r.blocks = {{"I1", "input", "high", 1},  {"G1", "gain", "normal", 1}, {"G2", "gain", "normal", 1}, {"S1", "stack", "marshall", 1},
                {"M1", "master", "volume", 1}, {"PI1", "pi", "longtail", 1}, {"P1", "power", "el34x4", 1}};
    r.nextInstance = 8;
    return r;
}

std::vector<std::string> namesOf(const AmpBuildResult& r, const std::string& prefix) {
    std::vector<std::string> out;
    for (const auto& n : r.partNames)
        if (n.rfind(prefix, 0) == 0) out.push_back(n);
    std::sort(out.begin(), out.end());
    return out;
}

// A short 0.1 V sine through the preamp and the power amp: every stage solves and nothing diverges.
void play(const AmpDef& def) {
    Preamp pre(def, 48000.0, 410.0);
    PowerAmp power(def, 48000.0);
    double peak = 0.0;
    bool finite = true;
    for (int i = 0; i < 4800; ++i) {
        const double out = power.process(pre.process(0.1 * std::sin(2.0 * 3.14159265358979 * 220.0 * i / 48000.0)));
        finite = finite && std::isfinite(out);
        peak = std::max(peak, std::abs(out));
    }
    CHECK(finite);
    CHECK(pre.newtonFailures() == 0);
    CHECK(peak > 0.0);
}

}  // namespace

TEST_CASE("a recipe builds and loads") {
    const BlockCatalogue cat = stubCatalogue();
    const AmpRecipe recipe = twoStageRecipe();
    const AmpBuildResult result = buildAmp(recipe, cat);
    INFO(result.error);
    REQUIRE(result.ok);

    const AmpDef def = loadBuiltAmp(result);
    CHECK(def.id == recipe.id);
    CHECK(def.name == "Test amp");
    REQUIRE(def.preamp.stages.size() == 2);
    CHECK(def.preamp.stages[0].links.size() == 1);
    CHECK(def.preamp.stages[0].links[0].from == "G2_in");
    CHECK(result.files.count("preamp.net") == 1);
    CHECK(result.files.count("stage2.net") == 1);
    CHECK(result.files.count("stage3.net") == 1);
    CHECK(result.files.count("poweramp.net") == 1);
    // The next block's linear load is repeated before the cut, and the link source sits at the cut node.
    CHECK(result.files.at("preamp.net").find("C G2_CIN G2_in 0 100p") != std::string::npos);
    CHECK(result.files.at("stage2.net").find("S VL2 G2_in 1 0") != std::string::npos);
    CHECK(result.files.at("stage3.net").find("R PI1_R17 y 0 1M") != std::string::npos);
    // Supply: 2 mA in all; the first two stages draw 1 mA each, the third none.
    CHECK(result.files.at("preamp.net").find("V VRAIL x 200 450") != std::string::npos);
    CHECK(result.files.at("stage3.net").find("V VRAIL x 100 450") != std::string::npos);

    // Knobs on the plugin's slots.
    CHECK(def.preamp.knobs[def.knobIndex("volume")].pot.top == "G1_VRT");
    CHECK(def.preamp.knobs[def.knobIndex("volume2")].pot.top == "G2_VRT");
    CHECK(def.preamp.knobs[def.knobIndex("bass")].pot.resistor == "S1_VR5");
    CHECK(def.preamp.knobs[def.knobIndex("master")].pot.top == "M1_VR2T");
    CHECK(def.power.presenceResistor == "PI1_VR6");
    CHECK(def.power.nfbResistor == "PI1_R22");
    CHECK(def.power.outputNode == "t16");
    REQUIRE(def.probes.size() == 3);
    CHECK(def.probes[0].label == "V1");
    CHECK(def.probes[0].node == "G1_p");
    CHECK(def.probes[1].node == "G2_p");
    CHECK(def.probes[2].label == "OUT");

    // Part names: unique, each one prefixed with an instance of the recipe or one of the fixed input parts.
    const std::set<std::string> fixed{"RSRC", "RPU1", "RPU2", "CPU", "RPL", "SWK1", "SWK2", "SWK4", "CCAB1", "CCAB2", "CCAB4"};
    const std::set<std::string> unique(result.partNames.begin(), result.partNames.end());
    CHECK(unique.size() == result.partNames.size());
    for (const auto& name : result.partNames) {
        bool prefixed = false;
        for (const auto& b : recipe.blocks) prefixed = prefixed || name.rfind(b.instance + "_", 0) == 0;
        INFO(name);
        CHECK((prefixed || fixed.count(name) == 1));
    }
    CHECK(unique.count("G2_RP") == 1);
    CHECK(unique.count("P1_RLOAD") == 1);

    play(def);

    // The same amp as one preamp netlist: no cuts, no stages.
    const AmpBuildResult mono = buildAmp(recipe, cat, true);
    INFO(mono.error);
    REQUIRE(mono.ok);
    const AmpDef monoDef = loadBuiltAmp(mono);
    CHECK(monoDef.preamp.stages.empty());
    CHECK(mono.files.count("stage2.net") == 0);
    CHECK(mono.files.at("preamp.net").find("V VRAIL x 100 450") != std::string::npos);
    CHECK(mono.files.at("preamp.net").find("S VL") == std::string::npos);
    CHECK(mono.partNames == result.partNames);
    play(monoDef);
}

TEST_CASE("a sixth gain pot is refused") {
    const BlockCatalogue cat = stubCatalogue();
    AmpRecipe r = twoStageRecipe();
    r.blocks.insert(r.blocks.begin() + 3, {{"G3", "gain", "normal", 1}, {"G4", "gain", "normal", 1}, {"G5", "gain", "normal", 1}, {"G6", "gain", "normal", 1}});
    const AmpBuildResult result = buildAmp(r, cat);
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("6 gain pots: at most five") != std::string::npos);
    CHECK_THROWS_AS(loadBuiltAmp(result), std::runtime_error);

    // Five are fine: the fourth and the fifth play on gain4 and gain5.
    r.blocks.erase(r.blocks.begin() + 6);
    const AmpBuildResult five = buildAmp(r, cat);
    INFO(five.error);
    REQUIRE(five.ok);
    const AmpDef def = loadBuiltAmp(five);
    CHECK(def.preamp.stages.size() == 5);
    CHECK(def.preamp.knobs[def.knobIndex("volume")].pot.top == "G1_VRT");
    CHECK(def.preamp.knobs[def.knobIndex("volume2")].pot.top == "G2_VRT");
    CHECK(def.preamp.knobs[def.knobIndex("clean_gain")].pot.top == "G3_VRT");
    CHECK(def.preamp.knobs[def.knobIndex("gain4")].pot.top == "G4_VRT");
    CHECK(def.preamp.knobs[def.knobIndex("gain5")].pot.top == "G5_VRT");
    std::vector<std::string> labels;
    for (const auto& u : def.ui)
        if (u.group == "GAIN") labels.push_back(u.param + " " + u.label);
    CHECK(labels == std::vector<std::string>{"volume GAIN 1", "volume2 GAIN 2", "clean_gain GAIN 3", "gain4 GAIN 4", "gain5 GAIN 5"});
    CHECK(builtGainSlots() == std::vector<std::string>{"volume", "volume2", "clean_gain", "gain4", "gain5"});
    play(def);

    // A block the catalogue does not have names itself.
    r.blocks[1].variant = "nope";
    r.blocks[1].version = 3;
    const AmpBuildResult missing = buildAmp(r, cat);
    CHECK_FALSE(missing.ok);
    CHECK(missing.error.find("gain") != std::string::npos);
    CHECK(missing.error.find("nope") != std::string::npos);
    CHECK(missing.error.find("3") != std::string::npos);
}

namespace {

// The value text of a part of a built amp's netlists ("R G2_RFT G2_c G3_in 774.573k" -> "774.573k"), "" when there is none.
std::string partValue(const AmpBuildResult& r, const std::string& part) {
    for (const auto& [file, text] : r.files) {
        std::istringstream is(text);
        for (std::string line; std::getline(is, line);) {
            std::istringstream ls(line);
            std::vector<std::string> t;
            for (std::string w; ls >> w;) t.push_back(w);
            if (t.size() >= 5 && t[1] == part) return t[4];
        }
    }
    return {};
}

double siValue(const std::string& text) {
    char* end = nullptr;
    double v = std::strtod(text.c_str(), &end);
    if (*end == 'k') v *= 1e3;
    if (*end == 'M') v *= 1e6;
    return v;
}

}  // namespace

TEST_CASE("a gain stage can be fixed: two resistors at its knob's default, no knob") {
    const BlockCatalogue cat = stubCatalogue();
    AmpRecipe r = twoStageRecipe();
    r.blocks.insert(r.blocks.begin() + 3, {{"G3", "gain", "normal", 1}, {"G4", "gain", "normal", 1}, {"G5", "gain", "normal", 1}});
    for (auto& b : r.blocks) b.fixedGain = b.kind == "gain" && b.instance != "G1";
    const AmpBuildResult result = buildAmp(r, cat);
    INFO(result.error);
    REQUIRE(result.ok);
    const AmpDef def = loadBuiltAmp(result);
    CHECK(def.preamp.stages.size() == 5);  // still cut after every gain stage
    // One gain knob, on volume; no gain2..5.
    CHECK(def.preamp.knobs[def.knobIndex("volume")].pot.top == "G1_VRT");
    for (const char* gone : {"volume2", "clean_gain", "gain4", "gain5"}) CHECK_THROWS(def.knobIndex(gone));
    std::vector<std::string> labels;
    for (const auto& u : def.ui)
        if (u.group == "GAIN") labels.push_back(u.param + " " + u.label);
    CHECK(labels == std::vector<std::string>{"volume GAIN"});
    // The fixed stages: G<n>_RFT and G<n>_RFB at the pot's default (0.6 of a 1M log pot), as the engine's taper puts the pot there; no VRT / VRB.
    const double f = potTaper(Taper::Log, 0.6), top = std::max(1e6 * (1.0 - f), 100.0), bottom = std::max(1e6 * f, 100.0);
    const std::set<std::string> names(result.partNames.begin(), result.partNames.end());
    for (const char* g : {"G2", "G3", "G4", "G5"}) {
        INFO(g);
        const std::string p = std::string(g) + "_";
        CHECK(names.count(p + "RFT") == 1);
        CHECK(names.count(p + "RFB") == 1);
        CHECK(names.count(p + "VRT") == 0);
        CHECK(names.count(p + "VRB") == 0);
        CHECK(std::abs(siValue(partValue(result, p + "RFT")) / top - 1.0) < 1e-5);
        CHECK(std::abs(siValue(partValue(result, p + "RFB")) / bottom - 1.0) < 1e-5);
    }
    CHECK(names.count("G1_VRT") == 1);
    CHECK(def.probes.size() == 6);  // V1..V5 and OUT: a fixed stage keeps its meter
    play(def);

    // At its default the fixed stage plays as the stage with a knob: the same divider.
    AmpRecipe knobs = r;
    for (auto& b : knobs.blocks) b.fixedGain = false;
    const AmpDef knobDef = loadBuiltAmp(buildAmp(knobs, cat));
    Preamp a(def, 48000.0, 410.0), b(knobDef, 48000.0, 410.0);
    double diff = 0.0, peak = 0.0;
    for (int i = 0; i < 2400; ++i) {
        const double in = 0.05 * std::sin(2.0 * 3.14159265358979 * 220.0 * i / 48000.0), ya = a.process(in), yb = b.process(in);
        diff = std::max(diff, std::abs(ya - yb));
        peak = std::max(peak, std::abs(yb));
    }
    CHECK(peak > 0.0);
    CHECK(diff < 1e-4 * peak);

    // The knob moves to the first stage that has one: G1 fixed, G3 on a knob -> G3 on volume.
    r.blocks[1].fixedGain = true;
    r.blocks[3].fixedGain = false;  // G3
    const AmpBuildResult moved = buildAmp(r, cat);
    INFO(moved.error);
    REQUIRE(moved.ok);
    const AmpDef movedDef = loadBuiltAmp(moved);
    CHECK(movedDef.preamp.knobs[movedDef.knobIndex("volume")].pot.top == "G3_VRT");
    CHECK_THROWS(movedDef.knobIndex("volume2"));

    // No gain knob at all is an amp too.
    for (auto& blk : r.blocks) blk.fixedGain = blk.kind == "gain";
    const AmpBuildResult none = buildAmp(r, cat);
    INFO(none.error);
    REQUIRE(none.ok);
    for (const auto& k : loadBuiltAmp(none).preamp.knobs) CHECK(k.name != "volume");

    // fixedGain belongs to gain stages.
    AmpRecipe stack = twoStageRecipe();
    stack.blocks[3].fixedGain = true;
    const AmpBuildResult refused = buildAmp(stack, cat);
    CHECK_FALSE(refused.ok);
    CHECK(refused.error.find("S1") != std::string::npos);
    CHECK(refused.error.find("gain stage") != std::string::npos);
}

TEST_CASE("a sixth gain stage is refused even when it is fixed") {
    const BlockCatalogue cat = stubCatalogue();
    AmpRecipe r = twoStageRecipe();
    r.blocks.insert(r.blocks.begin() + 3, {{"G3", "gain", "normal", 1}, {"G4", "gain", "normal", 1}, {"G5", "gain", "normal", 1}, {"G6", "gain", "normal", 1}});
    for (auto& b : r.blocks) b.fixedGain = b.kind == "gain" && b.instance != "G1";
    const AmpBuildResult result = buildAmp(r, cat);
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("6 gain stages: at most five") != std::string::npos);
    CHECK_THROWS(buildDrawings(r, cat));
}

TEST_CASE("dropping the edits of parts a build no longer has keeps the others") {
    const BlockCatalogue cat = stubCatalogue();
    AmpRecipe r = twoStageRecipe();
    r.partFactors = {{"G2_RK", 0.5}, {"G2_VRT", 2.0}, {"T:G2_V", 1.5}, {"G1_VRT", 3.0}, {"G2_RFT", 0.7}};
    r.blocks[2].fixedGain = true;
    const AmpBuildResult built = buildAmp(r, cat);
    INFO(built.error);
    REQUIRE(built.ok);
    dropVanishedEdits(r, "G2", built);
    // G2's pot sections are gone; its RK, its tube and its new RFT are there. G1's edits are not G2's business.
    CHECK(r.partFactors == std::map<std::string, double>{{"G2_RK", 0.5}, {"T:G2_V", 1.5}, {"G1_VRT", 3.0}, {"G2_RFT", 0.7}});
    r.blocks[2].fixedGain = false;
    dropVanishedEdits(r, "G2", buildAmp(r, cat));
    CHECK(r.partFactors == std::map<std::string, double>{{"G2_RK", 0.5}, {"T:G2_V", 1.5}, {"G1_VRT", 3.0}});
}

TEST_CASE("a fragment node without its $ is refused") {
    BlockCatalogue cat = stubCatalogue();
    // The plate node `p` lacks its `$`: used twice, both plates would be one node.
    cat.add(variant("gain", "leaky", {}, 1.0,
                    "T $V in p $k 12AX7\n"
                    "R $RP x p 100k\n"
                    "R $RK $k 0 2.7k\n"
                    "C $CC p out 0.022u\n"
                    "R $RL out 0 1M\n",
                    ""));
    AmpRecipe r = twoStageRecipe();
    r.blocks[1].variant = "leaky";
    r.blocks[2].variant = "leaky";
    for (bool monolithic : {false, true}) {
        const AmpBuildResult result = buildAmp(r, cat, monolithic);
        INFO(result.error);
        CHECK_FALSE(result.ok);
        CHECK(result.error.find("G1") != std::string::npos);
        CHECK(result.error.find("'p'") != std::string::npos);
        CHECK(result.error.find("T $V in p $k 12AX7") != std::string::npos);
    }

    // The power section may share only the listed literal nodes: an unknown one is refused too.
    BlockCatalogue cat2 = stubCatalogue();
    BlockVariantDef pi = *cat2.find("pi", "longtail", 1);
    pi.version = 2;
    pi.fragment += "R $RX $f2 stray 1M\n";
    cat2.add(pi);
    AmpRecipe r2 = twoStageRecipe();
    r2.blocks[5].version = 2;
    const AmpBuildResult bad = buildAmp(r2, cat2);
    INFO(bad.error);
    CHECK_FALSE(bad.ok);
    CHECK(bad.error.find("PI1") != std::string::npos);
    CHECK(bad.error.find("'stray'") != std::string::npos);
}

TEST_CASE("inserting a stage keeps the other names") {
    const BlockCatalogue cat = stubCatalogue();
    AmpRecipe r = twoStageRecipe();
    const AmpBuildResult before = buildAmp(r, cat);
    INFO(before.error);
    REQUIRE(before.ok);

    r.blocks.insert(r.blocks.begin() + 2, {"G3", "gain", "normal", 1});  // before G2
    const AmpBuildResult after = buildAmp(r, cat);
    INFO(after.error);
    REQUIRE(after.ok);

    for (const char* prefix : {"G1_", "G2_", "S1_", "M1_", "PI1_", "P1_"}) {
        INFO(prefix);
        CHECK(!namesOf(before, prefix).empty());
        CHECK(namesOf(before, prefix) == namesOf(after, prefix));
    }
    CHECK(namesOf(after, "G3_").size() == namesOf(after, "G2_").size());
    CHECK(loadBuiltAmp(after).preamp.stages.size() == 3);
}

TEST_CASE("every catalogue variant alone converges") {
    const BlockCatalogue& cat = embeddedBlocks();
    // The catalogue: one block of each kind in recipe order, the first listed variant is the default the others are built around.
    // An empty default ("") means the kind is left out of the recipe unless it is the kind under test (the cathode follower is optional).
    const std::vector<std::pair<std::string, std::vector<std::string>>> catalogue{
        {"input", {"high", "low"}},
        {"gain", {"normal", "cold", "hot", "diodes"}},
        {"follower", {"", "cf"}},
        {"stack", {"marshall", "fender", "vox", "hiwatt", "baxandall"}},
        {"master", {"volume", "none"}},
        {"pi", {"longtail", "cathodyne"}},
        {"power", {"el34x4", "el34x2", "6l6gcx2", "6l6gcx4", "el84x2", "el84x4", "6v6x2", "kt88x2", "kt88x4"}}};
    for (const auto& [kind, ids] : catalogue) {
        std::vector<std::string> have;
        for (const auto* v : cat.variants(kind)) have.push_back(v->id);
        std::vector<std::string> want;
        for (const auto& id : ids)
            if (!id.empty()) want.push_back(id);
        std::sort(have.begin(), have.end());
        std::sort(want.begin(), want.end());
        INFO(kind);
        CHECK(have == want);
    }

    for (const auto& [kind, ids] : catalogue)
        for (const auto* variant : cat.variants(kind)) {
            AmpRecipe r;
            r.id = "6f1c2d4e-0000-4000-8000-000000000003";
            r.name = "Catalogue " + kind + "/" + variant->id;
            int n = 1;
            for (const auto& [k, defaults] : catalogue) {
                const std::string id = k == kind ? variant->id : defaults.front();
                if (id.empty()) continue;
                const BlockVariantDef* def = cat.find(k, id, 0);
                INFO(k + "/" + id);
                REQUIRE(def != nullptr);
                r.blocks.push_back({"B" + std::to_string(n++), k, id, def->version});
            }
            const AmpBuildResult result = buildAmp(r, cat);
            INFO(r.name);
            INFO(result.error);
            REQUIRE(result.ok);
            const AmpDef def = loadBuiltAmp(result);

            // 0.5 s at 48 kHz; the amplitude of the output's 220 Hz component over the last 0.25 s (55 whole cycles: one exact DFT bin).
            auto run = [&](double volts) {
                FullAmp amp(def, 48000.0);
                std::vector<double> knobs;
                for (const auto& k : def.preamp.knobs) knobs.push_back(k.def);
                amp.setKnobs(knobs, def.power.presenceDefault);
                const double w = 2.0 * 3.14159265358979 * 220.0 / 48000.0;
                double re = 0.0, im = 0.0;
                bool finite = true;
                for (int i = 0; i < 24000; ++i) {
                    const double out = amp.process(volts * std::sin(w * i));
                    finite = finite && std::isfinite(out);
                    if (i >= 12000) {
                        re += out * std::cos(w * i);
                        im += out * std::sin(w * i);
                    }
                }
                REQUIRE(amp.newtonFailures() == 0);
                REQUIRE(finite);
                return 2.0 * std::sqrt(re * re + im * im) / 12000.0;
            };
            // The signal must get through: the 220 Hz component with the 0.1 V sine at least 20 dB (x10) above the same run with no input
            // (the supply's mains ripple and the settling reach the output without any signal). A fixed floor too, for a silent run of exactly 0.
            const double silent = run(0.0), sine = run(0.1);
            INFO("220 Hz: silent " << silent << " V, sine " << sine << " V");
            REQUIRE(sine > 10.0 * silent);
            REQUIRE(sine > 1e-3);
        }
}

TEST_CASE("the cathode follower's output sits at 0 V DC wherever it is placed") {
    const BlockCatalogue& cat = embeddedBlocks();
    // The follower before a gain stage (its output on a bare grid) and straight into the master pot (no stack to block its DC).
    // `junction`: the node joining the follower's out to the next block's in (named after the next block's instance).
    struct Case { std::vector<std::pair<std::string, std::string>> blocks; std::string junction; };
    const std::vector<Case> cases{
        {{{"input", "high"}, {"follower", "cf"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"},
          {"power", "el34x4"}},
         "B3_in"},
        {{{"input", "high"}, {"gain", "normal"}, {"follower", "cf"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}},
         "B4_in"}};
    for (const Case& c : cases) {
        AmpRecipe r;
        r.id = "6f1c2d4e-0000-4000-8000-000000000004";
        r.name = "Follower before " + c.junction;
        int n = 1;
        for (const auto& [kind, id] : c.blocks) {
            const BlockVariantDef* def = cat.find(kind, id, 0);
            REQUIRE(def != nullptr);
            r.blocks.push_back({"B" + std::to_string(n++), kind, id, def->version});
        }
        const AmpBuildResult result = buildAmp(r, cat);
        INFO(r.name);
        INFO(result.error);
        REQUIRE(result.ok);
        const AmpDef def = loadBuiltAmp(result);

        // The preamp's netlists in the solver's order (first netlist, then the stages); the junction's node in each one that has it.
        std::vector<std::string> texts{def.preamp.netlistText};
        for (const auto& s : def.preamp.stages) texts.push_back(s.netlistText);
        std::vector<std::pair<std::size_t, Node>> at;
        for (std::size_t i = 0; i < texts.size(); ++i) {
            const ParsedNetlist net = parseNetlist(texts[i]);
            if (net.nodes.count(c.junction)) at.emplace_back(i, net.node(c.junction));
        }
        REQUIRE(!at.empty());

        auto run = [&](double volts, bool checkDc) {
            FullAmp amp(def, 48000.0);
            std::vector<double> knobs;
            for (const auto& k : def.preamp.knobs) knobs.push_back(k.def);
            amp.setKnobs(knobs, def.power.presenceDefault);
            const double w = 2.0 * 3.14159265358979 * 220.0 / 48000.0;
            double re = 0.0, im = 0.0;
            bool finite = true;
            for (int i = 0; i < 24000; ++i) {
                const double out = amp.process(volts * std::sin(w * i));
                finite = finite && std::isfinite(out);
                if (i >= 12000) {
                    re += out * std::cos(w * i);
                    im += out * std::sin(w * i);
                }
            }
            REQUIRE(amp.newtonFailures() == 0);
            REQUIRE(finite);
            if (checkDc)  // after 0.5 s at rest the junction holds its DC level
                for (const auto& [stage, node] : at) {
                    const double dc = amp.pre().solver(stage).voltage(node);
                    INFO("DC at " << c.junction << " in preamp netlist " << stage << ": " << dc << " V");
                    CHECK(std::abs(dc) < 1.0);
                }
            return 2.0 * std::sqrt(re * re + im * im) / 12000.0;
        };
        const double silent = run(0.0, true), sine = run(0.1, false);
        INFO("220 Hz: silent " << silent << " V, sine " << sine << " V");
        REQUIRE(sine > 10.0 * silent);
        REQUIRE(sine > 1e-3);
    }
}

namespace {

AmpRecipe recipeOf(const BlockCatalogue& cat, const std::string& name, const std::vector<std::pair<std::string, std::string>>& blocks) {
    AmpRecipe r;
    r.id = "6f1c2d4e-0000-4000-8000-000000000005";
    r.name = name;
    int n = 1;
    for (const auto& [kind, id] : blocks) {
        const BlockVariantDef* def = cat.find(kind, id, 0);
        INFO(kind + "/" + id);
        REQUIRE(def != nullptr);
        r.blocks.push_back({"B" + std::to_string(n++), kind, id, def->version});
    }
    return r;
}

std::string describe(const std::vector<std::pair<std::string, std::string>>& blocks) {
    std::string s;
    for (const auto& [kind, id] : blocks) s += (s.empty() ? "" : " > ") + kind + "/" + id;
    return s;
}

// The built amp with its default knobs, `seconds` of a 220 Hz sine at `volts`: every netlist solves (no Newton failure) and the output stays
// finite. `watch` (nodes of the preamp): returns the largest |voltage| each one reached over the second half of the run (after the
// power-up transient), read in the last netlist that has it (the block's own; an earlier one only holds its linear input load).
// `failures`: when given, the Newton failures are counted there instead of failing the test (the caller decides).
std::vector<double> converges(const AmpDef& def, double volts, double seconds, const std::vector<std::string>& watch = {}, std::uint64_t* failures = nullptr) {
    std::vector<std::string> texts{def.preamp.netlistText};
    for (const auto& s : def.preamp.stages) texts.push_back(s.netlistText);
    std::vector<std::pair<std::size_t, Node>> at;
    for (const auto& name : watch) {
        at.emplace_back(texts.size(), Node{});
        for (std::size_t i = 0; i < texts.size(); ++i) {
            const ParsedNetlist net = parseNetlist(texts[i]);
            if (net.nodes.count(name)) at.back() = {i, net.node(name)};
        }
        INFO(name);
        REQUIRE(at.back().first < texts.size());
    }
    FullAmp amp(def, 48000.0);
    std::vector<double> knobs;
    for (const auto& k : def.preamp.knobs) knobs.push_back(k.def);
    amp.setKnobs(knobs, def.power.presenceDefault);
    const double w = 2.0 * 3.14159265358979 * 220.0 / 48000.0;
    bool finite = true;
    std::vector<double> peak(watch.size(), 0.0);
    for (int i = 0, n = int(seconds * 48000.0); i < n; ++i) {
        finite = finite && std::isfinite(amp.process(volts * std::sin(w * i)));
        if (2 * i >= n)
            for (std::size_t k = 0; k < at.size(); ++k) peak[k] = std::max(peak[k], std::abs(amp.pre().solver(at[k].first).voltage(at[k].second)));
    }
    if (failures) *failures = amp.newtonFailures();
    else CHECK(amp.newtonFailures() == 0);
    CHECK(finite);
    return peak;
}

}  // namespace

TEST_CASE("sampled block combinations build and converge or are refused with a reason", "[slow]") {
    const BlockCatalogue& cat = embeddedBlocks();
    const std::vector<std::string> inputs{"high", "low"}, gains{"normal", "cold", "hot", "diodes"},
        stacks{"marshall", "fender", "vox", "hiwatt", "baxandall"}, masters{"volume", "none"}, pis{"longtail", "cathodyne"},
        powers{"el34x4", "el34x2", "6l6gcx2", "6l6gcx4", "el84x2", "el84x4", "6v6x2", "kt88x2", "kt88x4"};
    // A fixed seed and std::mt19937 (its sequence is fixed by the standard): the same 60 recipes on every machine. The first 18 pair every
    // phase inverter with every power block; stack and gain-stage count (1 to 5: every gain variant has a gain pot, and the builder takes
    // at most five) run through all 25 pairs; the rest is drawn. None of them may be refused: a refusal here is a regression.
    std::mt19937 rng(20261201u);
    auto pick = [&](const std::vector<std::string>& v) { return v[rng() % v.size()]; };
    std::set<std::pair<std::string, std::string>> pairs;
    std::set<std::pair<std::string, int>> stackStages;
    for (int i = 0; i < 60; ++i) {
        std::vector<std::pair<std::string, std::string>> blocks{{"input", pick(inputs)}};
        const int stages = 1 + (i / 5) % 5;
        const int follower = rng() % 3 == 0 ? int(rng() % stages) : -1;  // a cathode follower after this gain stage, in one recipe of three
        for (int g = 0; g < stages; ++g) {
            blocks.push_back({"gain", pick(gains)});
            if (g == follower) blocks.push_back({"follower", "cf"});
        }
        const std::string pi = i < 18 ? pis[std::size_t(i) % 2] : pick(pis), power = i < 18 ? powers[std::size_t(i) / 2] : pick(powers);
        blocks.push_back({"stack", stacks[std::size_t(i) % stacks.size()]});
        blocks.push_back({"master", pick(masters)});
        blocks.push_back({"pi", pi});
        blocks.push_back({"power", power});

        const AmpBuildResult result = buildAmp(recipeOf(cat, "Sweep " + std::to_string(i), blocks), cat);
        INFO("recipe " << i << ": " << describe(blocks));
        INFO("refused: " << result.error);
        REQUIRE(result.ok);
        // Up to three gain stages every recipe solves. Four and five stages may not at their default knobs; such an amp must then be
        // refused by the validation (what a user slot runs before it plays an amp), with a reason.
        const AmpDef def = loadBuiltAmp(result);
        std::uint64_t failures = 0;
        converges(def, 0.1, 0.25, {}, stages >= 4 ? &failures : nullptr);
        if (failures > 0) {
            const ValidationResult v = validateAmp(def, builtGainSlots());
            std::string why;
            for (const auto& s : v.reasons) why += "\n  " + s;
            INFO(failures << " Newton failures at the default knobs; validation:" << why);
            if (std::getenv("SAS_SWEEP_VERBOSE")) std::printf("recipe %d (%s): %llu Newton failures, validation:%s\n", i, describe(blocks).c_str(), (unsigned long long)failures, v.ok ? " passes" : why.c_str());
            CHECK_FALSE(v.ok);
            CHECK_FALSE(v.reasons.empty());
        }
        pairs.insert({pi, power});
        stackStages.insert({blocks[blocks.size() - 4].second, stages});
    }
    CHECK(pairs.size() == pis.size() * powers.size());
    CHECK(stackStages.size() == stacks.size() * 5);

    // Refused with a reason: six gain stages are one gain pot too many for the plugin's five gain slots, and the error says so.
    for (int stages : {6}) {
        std::vector<std::pair<std::string, std::string>> blocks{{"input", "high"}};
        for (int g = 0; g < stages; ++g) blocks.push_back({"gain", gains[std::size_t(g) % gains.size()]});
        for (const auto& b : std::vector<std::pair<std::string, std::string>>{
                 {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}})
            blocks.push_back(b);
        const AmpBuildResult result = buildAmp(recipeOf(cat, "Too many gain stages", blocks), cat);
        INFO(describe(blocks));
        INFO(result.error);
        CHECK_FALSE(result.ok);
        CHECK(result.error.find(std::to_string(stages) + " gain pots: at most five") != std::string::npos);
    }

    // The clipping diodes behind another gain stage, driven hard (0.3 V): they conduct (their node is held well below the block input) and every
    // netlist still solves.
    for (const auto& pi : pis) {
        const std::vector<std::pair<std::string, std::string>> blocks{{"input", "high"}, {"gain", "hot"}, {"gain", "diodes"}, {"stack", "marshall"},
                                                                      {"master", "volume"}, {"pi", pi}, {"power", "el34x4"}};
        const AmpBuildResult result = buildAmp(recipeOf(cat, "Diodes behind a gain stage", blocks), cat);
        INFO(describe(blocks));
        INFO(result.error);
        REQUIRE(result.ok);
        const auto peak = converges(loadBuiltAmp(result), 0.3, 0.25, {"B3_in", "B3_g"});
        INFO("peaks: block input " << peak[0] << " V, diodes' node " << peak[1] << " V");
        CHECK(peak[1] > 1.0);
        CHECK(peak[1] < 0.5 * peak[0]);  // without the diodes the node follows the input (only 56p behind 27k)
    }

    // The two-knob stacks: the loaded amp has treble and bass, and no middle.
    for (const char* stack : {"vox", "baxandall"}) {
        const std::vector<std::pair<std::string, std::string>> blocks{{"input", "high"}, {"gain", "normal"}, {"stack", stack},
                                                                      {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}};
        const AmpBuildResult result = buildAmp(recipeOf(cat, std::string("Two knobs ") + stack, blocks), cat);
        INFO(stack);
        INFO(result.error);
        REQUIRE(result.ok);
        const AmpDef def = loadBuiltAmp(result);
        std::set<std::string> names;
        for (const auto& k : def.preamp.knobs) names.insert(k.name);
        CHECK(names.count("treble") == 1);
        CHECK(names.count("bass") == 1);
        CHECK(names.count("middle") == 0);
        CHECK_THROWS(def.knobIndex("middle"));
    }
}

namespace {

constexpr double kSplitFs = 96000.0, kSplitPi = 3.14159265358979323846;

void splitFft(std::vector<std::complex<double>>& a) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kSplitPi / double(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (std::size_t j = 0; j < len / 2; ++j) {
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Third-octave band levels (dB), 63 Hz to 8 kHz, of the last 2^16 samples.
std::vector<double> thirdOctaveBands(const std::vector<double>& x) {
    const std::size_t n = 1 << 16;
    std::vector<std::complex<double>> a(n);
    for (std::size_t i = 0; i < n; ++i) a[i] = x[x.size() - n + i] * (0.5 - 0.5 * std::cos(2 * kSplitPi * double(i) / double(n)));
    splitFft(a);
    std::vector<double> out;
    for (int k = 0; 63.0 * std::pow(2.0, k / 3.0) < 9000.0; ++k) {
        const double fc = 63.0 * std::pow(2.0, k / 3.0), lo = fc / std::pow(2.0, 1.0 / 6.0), hi = fc * std::pow(2.0, 1.0 / 6.0);
        double e = 0;
        for (std::size_t i = 1; i < n / 2; ++i) {
            const double f = double(i) * kSplitFs / double(n);
            if (f >= lo && f < hi) e += std::norm(a[i]);
        }
        out.push_back(10.0 * std::log10(e + 1e-30));
    }
    return out;
}

double splitRmsDb(const std::vector<double>& x, std::size_t from) {
    double e = 0;
    for (std::size_t i = from; i < x.size(); ++i) e += x[i] * x[i];
    return 10.0 * std::log10(e / double(x.size() - from) + 1e-30);
}

// split_check's guitar-like input (three sines and a little deterministic noise) through the amp (Normal mode: full circuits, tables, 96 kHz).
// `gridOf` (instances of the one-netlist amp): the highest grid-to-cathode voltage those gain blocks reach, written to `gridPeak`.
std::vector<double> guitarThrough(const AmpDef& def, double peak, double gainKnob, const std::vector<std::string>& gridOf = {}, double* gridPeak = nullptr) {
    FullAmp amp(def, kSplitFs, false, true);
    std::vector<double> knobs;
    for (const auto& k : def.preamp.knobs) knobs.push_back(k.def);
    if (gainKnob >= 0.0)
        for (std::size_t i = 0; i < knobs.size(); ++i)
            for (const auto& slot : builtGainSlots())
                if (def.preamp.knobs[i].name == slot) knobs[i] = gainKnob;
    amp.setKnobs(knobs, def.power.presenceDefault);
    const ParsedNetlist net = parseNetlist(def.preamp.netlistText);
    double vgkMax = -1e9;
    const std::size_t n = std::size_t(kSplitFs * 1.5);
    std::vector<double> out(n);
    std::uint64_t st = 0x123456789abcdef0ull;
    for (std::size_t i = 0; i < n; ++i) {
        st = st * 6364136223846793005ull + 1442695040888963407ull;
        const double noise = double(st >> 11) / double(1ull << 53) - 0.5, t = double(i) / kSplitFs;
        const double vin = peak * (0.6 * std::sin(2 * kSplitPi * 110.0 * t) + 0.3 * std::sin(2 * kSplitPi * 330.7 * t + 0.4) +
                                   0.1 * std::sin(2 * kSplitPi * 1234.5 * t) + 0.02 * noise);
        out[i] = amp.process(vin);
        if (i >= n / 2)
            for (const auto& inst : gridOf)
                vgkMax = std::max(vgkMax, amp.pre().solver(0).voltage(net.node(inst + "_g")) - amp.pre().solver(0).voltage(net.node(inst + "_k")));
    }
    CHECK(amp.newtonFailures() == 0);
    if (gridPeak) *gridPeak = vgkMax;
    return out;
}

}  // namespace

// Three tiers of assertions, because a cut hides grid conduction: the stage behind a cut is driven by an ideal source, so the current its grid
// draws never loads the pot before it (the upstream stage only gets the linear part of the input network, see docs/PLAN_CPU.md; the hand-split
// factory amps have the same limit, e.g. the SVT channel 2 note there). The gain blocks put a 68k stopper (RS) in front of the grid, and the
// repeated load keeps it, which is what holds most of it together. Where the grid still conducts, the split differs from the one-netlist amp a
// little in level and in the strong bands, and more in the weak intermod bands (40 dB below the loudest).
// Classification, by the highest grid-to-cathode voltage the gain blocks behind a cut reach in the one-netlist amp (second half of the run):
//  Tier A (strict: level within 0.5 dB, every band within 40 dB of the level within 1 dB): below -0.5 V, i.e. no grid conducts behind a cut.
//   That is the 1 gain stage recipe, all six rows (every row of both 3-stage recipes reaches -0.11 V or more, the onset of conduction).
//  Tier B1 (3-stage recipes, default knobs, 0.05 / 0.15 / 0.3 V): level within 1.5 dB, bands within 20 dB of the loudest band within 2 dB,
//   bands within 40 dB of the level within 6 dB.
//  Tier B2 (3-stage recipes, every gain pot at 0.8): level within 2.5 dB, loudest-20 dB bands within 4.5 dB, 40 dB bands within 10.5 dB.
//  Measured with the stoppers (level dB / worst band within 20 dB / within 40 dB / grid peak V), marshall, default 0.05, 0.15, 0.3 V:
//   +0.33/0.58/2.75/-0.04, +0.51/0.58/2.48/+0.16, +0.67/0.70/2.78/+0.27; pots 0.8: +0.78/3.07/4.05/+0.19, +1.22/1.74/3.74/+0.39, +1.24/1.45/2.04/+0.40.
//   Fender: +0.08/0.20/3.00/-0.11, +0.30/0.31/1.24/+0.11, +0.47/0.48/4.69/+0.23; pots 0.8: +0.67/0.78/9.24/+0.14, +0.95/1.15/7.87/+0.35, +0.96/0.98/8.56/+0.40.
//  Each bound is the worst measured value of its tier plus at least 1 dB (worst: 0.67, 0.70, 4.69 | 1.24, 3.07, 9.24).
//
// The recipes have no gain/diodes and no follower/cf on purpose: the diodes block's load.net holds only its linear part, so a split build
// differs from the one-netlist build while the diodes clip (known and accepted).
TEST_CASE("a built amp split in stages matches its one-netlist version", "[slow]") {
    const BlockCatalogue& cat = embeddedBlocks();
    using Blocks = std::vector<std::pair<std::string, std::string>>;
    const std::vector<std::pair<std::string, Blocks>> recipes{
        {"3 gain stages",
         {{"input", "high"}, {"gain", "normal"}, {"gain", "hot"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}}},
        // The brief asked for five gain stages, but the builder took at most three gain pots when the tiers below were measured, so the
        // second recipe is another three-stage mix with the other stack (the builder now takes five; these tiers are not measured for them).
        {"3 gain stages, fender",
         {{"input", "high"}, {"gain", "cold"}, {"gain", "hot"}, {"gain", "normal"}, {"stack", "fender"}, {"master", "volume"}, {"pi", "longtail"},
          {"power", "el34x4"}}},
        {"1 gain stage", {{"input", "high"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}}},
        // Task 14: the first recipe with its second and third stages fixed (one gain knob): a fixed stage is the same divider at the pot's
        // default, so the cut stage sees what it sees in the one-netlist build.
        {"3 gain stages, 2 fixed",
         {{"input", "high"}, {"gain", "normal"}, {"gain", "hot"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}}},
    };
    for (const auto& [name, blocks] : recipes) {
        AmpRecipe recipe = recipeOf(cat, name, blocks);
        if (name == "3 gain stages, 2 fixed") recipe.blocks[2].fixedGain = recipe.blocks[3].fixedGain = true;
        const AmpBuildResult split = buildAmp(recipe, cat), full = buildAmp(recipe, cat, true);
        INFO(name << ": " << split.error << full.error);
        REQUIRE(split.ok);
        REQUIRE(full.ok);
        const AmpDef splitDef = loadBuiltAmp(split), fullDef = loadBuiltAmp(full);
        CHECK(splitDef.preamp.stages.size() == std::size_t(std::count_if(blocks.begin(), blocks.end(), [](const auto& b) { return b.first == "gain"; })));
        for (double gain : {-1.0, 0.8})  // the amp's default knobs, then every gain pot at 0.8
            for (double peak : {0.05, 0.15, 0.3}) {
                double grid = -1e9;
                std::vector<std::string> cutGrids;  // the gain blocks whose grid sits behind a cut (every gain block after the first)
                for (std::size_t g = 1, nth = 0; g < blocks.size(); ++g)
                    if (blocks[g].first == "gain" && nth++ > 0) cutGrids.push_back("B" + std::to_string(g + 1));
                const auto a = guitarThrough(splitDef, peak, gain), b = guitarThrough(fullDef, peak, gain, cutGrids, &grid);
                const auto ba = thirdOctaveBands(a), bb = thirdOctaveBands(b);
                const double levelB = splitRmsDb(b, b.size() / 2), levelDiff = splitRmsDb(a, a.size() / 2) - levelB;
                double worst = 0;
                for (std::size_t i = 0; i < ba.size(); ++i)
                    if (bb[i] > levelB - 40.0) worst = std::max(worst, std::abs(ba[i] - bb[i]));
                const double loudest = *std::max_element(bb.begin(), bb.end());
                double worst20 = 0;
                for (std::size_t i = 0; i < ba.size(); ++i)
                    if (bb[i] > loudest - 20.0) worst20 = std::max(worst20, std::abs(ba[i] - bb[i]));
                if (std::getenv("SAS_SPLIT_VERBOSE")) std::printf("%-22s gain %+.1f in %.2f V: level %+.2f dB, worst band %.2f dB, top bands %.2f dB, grid peak %+.2f V\n", name.c_str(), gain, peak, levelDiff, worst, worst20, grid);
                INFO(name << ", gain pots " << (gain < 0 ? "default" : "0.8") << ", " << peak << " V: level " << levelDiff << " dB, worst band " << worst << " dB");
                if (grid < -0.5) {  // tier A: no grid conducts behind a cut
                    CHECK(std::abs(levelDiff) < 0.5);
                    CHECK(worst < 1.0);
                } else if (gain < 0) {  // tier B1
                    CHECK(std::abs(levelDiff) < 1.5);
                    CHECK(worst20 < 2.0);
                    CHECK(worst < 6.0);
                } else {  // tier B2
                    CHECK(std::abs(levelDiff) < 2.5);
                    CHECK(worst20 < 4.5);
                    CHECK(worst < 10.5);
                }
            }
    }
}

namespace {

// The ids of an SVG text, in order.
std::vector<std::string> svgIds(const std::string& svg) {
    std::vector<std::string> out;
    for (std::size_t at = svg.find(" id=\""); at != std::string::npos; at = svg.find(" id=\"", at + 5)) {
        const std::size_t from = at + 5, to = svg.find('"', from);
        out.push_back(svg.substr(from, to - from));
    }
    return out;
}

// Well-formed enough for juce::XmlDocument: every tag closed in order, every attribute quoted. Returns "" or what is wrong.
std::string tagBalance(const std::string& svg) {
    std::vector<std::string> open;
    for (std::size_t at = svg.find('<'); at != std::string::npos; at = svg.find('<', at + 1)) {
        const std::size_t end = svg.find('>', at);
        if (end == std::string::npos) return "a tag is not closed";
        const std::string tag = svg.substr(at + 1, end - at - 1);
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        if (std::count(tag.begin(), tag.end(), '"') % 2 != 0) return "odd quotes in <" + tag + ">";
        if (tag[0] == '/') {
            if (open.empty() || open.back() != tag.substr(1)) return "</" + tag.substr(1) + "> closes " + (open.empty() ? "nothing" : open.back());
            open.pop_back();
        } else if (tag.back() != '/') {
            open.push_back(tag.substr(0, tag.find_first_of(" \t\n")));
        }
    }
    return open.empty() ? "" : "<" + open.back() + "> is never closed";
}

double attr(const std::string& tag, const std::string& name) {
    const std::size_t at = tag.find(" " + name + "=\"");
    return at == std::string::npos ? 0.0 : std::atof(tag.c_str() + at + name.size() + 3);
}

// The drawings of a built amp hold what plugin/CircuitPage.cpp reads: the knobs, the stage wires, the tubes, and a value anchor with the
// netlist's value for every part (but the pots' sections, which are the knobs, and the guitar and cable model behind the input jack).
void checkDrawings(const AmpRecipe& recipe, const AmpBuildResult& result, const AmpDef& def, const AmpDrawings& d) {
    const std::string both = d.preampSvg + d.powerSvg;
    CHECK(both.find('$') == std::string::npos);
    CHECK(tagBalance(d.preampSvg) == "");
    CHECK(tagBalance(d.powerSvg) == "");
    const auto preIds = svgIds(d.preampSvg), powerIds = svgIds(d.powerSvg);
    std::vector<std::string> ids = preIds;
    ids.insert(ids.end(), powerIds.begin(), powerIds.end());
    std::map<std::string, int> count;
    for (const auto& id : ids) ++count[id];
    for (const auto& [id, n] : count) {
        INFO("id " << id);
        CHECK(n == 1);
    }
    auto has = [&](const std::vector<std::string>& list, const std::string& id) { return std::find(list.begin(), list.end(), id) != list.end(); };

    // One pot per knob.
    for (const auto& k : def.preamp.knobs) {
        INFO("knob " << k.name);
        CHECK(count["pot_" + k.name] == 1);
    }
    if (!def.power.presenceResistor.empty()) CHECK(has(powerIds, "pot_presence"));
    std::size_t pots = 0;
    for (const auto& id : ids) pots += id.rfind("pot_", 0) == 0;
    CHECK(pots == def.preamp.knobs.size() + (def.power.presenceResistor.empty() ? 0 : 1));

    // A wire for every stage the page knows, the input jack, the arrow to the power amp, the speaker.
    CHECK(has(preIds, "wire_INPUT"));
    for (const auto& p : def.probes) {
        INFO("probe " << p.label);
        CHECK(has(preIds, "wire_" + p.label));
    }
    for (const char* id : {"jack_in", "next_power"}) CHECK(has(preIds, id));
    for (const char* id : {"wire_POWER", "wire_SPEAKER", "spk_cone_p"}) CHECK(has(powerIds, id));

    // A tube per gain stage or follower, the phase inverter and the output pair.
    std::size_t preTubes = 0, wantPre = 0;
    for (const auto& id : preIds) preTubes += id.rfind("tube_", 0) == 0;
    bool pi = false;
    for (const auto& b : recipe.blocks) {
        wantPre += b.kind == "gain" || b.kind == "follower";
        pi = pi || b.kind == "pi";
    }
    CHECK(preTubes == wantPre);
    std::size_t powerTubes = 0;
    for (const auto& id : powerIds)
        if (id.rfind("tube_", 0) == 0) {
            ++powerTubes;
            CHECK((id.rfind("tube_PI-", 0) == 0 || id.rfind("tube_PA-", 0) == 0 || id.rfind("tube_PB-", 0) == 0));
        }
    CHECK(powerTubes == (pi ? 3u : 2u));

    // The values: every anchor names a part, with the part's value in the netlist.
    std::map<std::string, std::string> values, kinds;
    for (const auto& [file, text] : result.files) {
        std::istringstream is(text);
        for (std::string line; std::getline(is, line);) {
            std::istringstream ls(line);
            std::vector<std::string> t;
            for (std::string w; ls >> w;) t.push_back(w);
            if (t.size() >= 5 && (t[0] == "R" || t[0] == "C")) {
                values[t[1]] = t[4];
                kinds[t[1]] = t[0];
            }
        }
    }
    std::map<std::string, std::string> anchored;
    for (const auto& id : ids) {
        if (id.size() < 6 || id.compare(0, 3, "val") != 0 || id[4] != '_') continue;
        const std::size_t text = id.find('_', 5) + 1, at = id.find('@');
        if (at == std::string::npos) continue;
        const std::string name = id.substr(at + 3);
        INFO("anchor " << id);
        CHECK(anchored.count(name) == 0);
        anchored[name] = id.substr(text, at - text);
        REQUIRE(values.count(name) == 1);
        CHECK(anchored[name] == values[name]);
        CHECK(id.substr(at + 1, 1) == kinds[name]);
    }
    std::set<std::string> skip{"RPU1", "RPU2", "RPL", "SWK1", "SWK2", "SWK4", "CCAB1", "CCAB2", "CCAB4"};
    for (const auto& k : def.preamp.knobs)
        for (const auto* s : {&k.pot.top, &k.pot.bottom, &k.pot.resistor}) skip.insert(*s);
    skip.insert(def.power.presenceResistor);
    skip.insert(def.power.presenceComplement);
    for (const auto& name : result.partNames) {
        if (skip.count(name)) continue;
        INFO("part " << name);
        CHECK(anchored.count(name) == 1);
    }

    // The declared size holds every part of every row.
    for (const auto* svg : {&d.preampSvg, &d.powerSvg}) {
        const std::size_t open = svg->find("<svg"), close = svg->find('>', open);
        REQUIRE(open != std::string::npos);
        const std::string root = svg->substr(open, close - open);
        const double w = attr(root, "width"), h = attr(root, "height");
        CHECK(root.find("viewBox=\"0 0 " + std::to_string(int(w)) + " " + std::to_string(int(h)) + "\"") != std::string::npos);
        double right = 0.0, bottom = 0.0;
        for (std::size_t at = svg->find("<ellipse"); at != std::string::npos; at = svg->find("<ellipse", at + 1)) {
            const std::string tag = svg->substr(at, svg->find('>', at) - at);
            right = std::max(right, attr(tag, "cx") + attr(tag, "rx"));
            bottom = std::max(bottom, attr(tag, "cy") + attr(tag, "ry"));
        }
        for (std::size_t at = svg->find("<rect"); at != std::string::npos; at = svg->find("<rect", at + 1)) {
            const std::string tag = svg->substr(at, svg->find('>', at) - at);
            right = std::max(right, attr(tag, "x") + attr(tag, "width"));
            bottom = std::max(bottom, attr(tag, "y") + attr(tag, "height"));
        }
        CHECK(right <= w);
        CHECK(bottom <= h);
        CHECK(bottom > 0.0);
    }
}

}  // namespace

TEST_CASE("a built amp's drawing has what the Circuit page reads") {
    const BlockCatalogue& cat = embeddedBlocks();
    const AmpRecipe recipe = recipeOf(cat, "Drawn amp", {{"input", "high"}, {"gain", "normal"}, {"gain", "cold"}, {"follower", "cf"}, {"gain", "hot"},
                                                         {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}});
    const AmpBuildResult result = buildAmp(recipe, cat);
    INFO(result.error);
    REQUIRE(result.ok);
    const AmpDef def = loadBuiltAmp(result);
    REQUIRE(def.preamp.knobs.size() == 7);  // three gains on volume, volume2 and clean_gain, the stack, the master
    const AmpDrawings d = buildDrawings(recipe, cat);
    checkDrawings(recipe, result, def, d);
    CHECK(d.preampSvg.find("@R:B2_RA\"") != std::string::npos);  // the anchors bind to the prefixed netlist names
    // Three gain blocks do not fit in one row of 1320: the drawing wraps.
    const std::size_t h = d.preampSvg.find("height=\"");
    CHECK(std::atof(d.preampSvg.c_str() + h + 8) > 800.0);

    // Five gain stages: the fourth and fifth pots are drawn on gain4 and gain5, as amp.json has them.
    const AmpRecipe five = recipeOf(cat, "Five stages", {{"input", "high"}, {"gain", "normal"}, {"gain", "cold"}, {"gain", "hot"}, {"gain", "diodes"},
                                                         {"gain", "normal"}, {"stack", "fender"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}});
    const AmpBuildResult fiveResult = buildAmp(five, cat);
    INFO(fiveResult.error);
    REQUIRE(fiveResult.ok);
    const AmpDef fiveDef = loadBuiltAmp(fiveResult);
    const AmpDrawings fiveDrawings = buildDrawings(five, cat);
    checkDrawings(five, fiveResult, fiveDef, fiveDrawings);
    CHECK(fiveDrawings.preampSvg.find("pot_gain4") != std::string::npos);
    CHECK(fiveDrawings.preampSvg.find("pot_gain5") != std::string::npos);
    CHECK(fiveDrawings.preampSvg.find("pot_gain\"") == std::string::npos);
}

TEST_CASE("a fixed gain stage is drawn with its two resistors instead of a knob") {
    const BlockCatalogue& cat = embeddedBlocks();
    AmpRecipe five = recipeOf(cat, "One knob", {{"input", "high"}, {"gain", "normal"}, {"gain", "cold"}, {"gain", "hot"}, {"gain", "diodes"},
                                                {"gain", "normal"}, {"stack", "fender"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}});
    for (std::size_t i = 2; i <= 5; ++i) five.blocks[i].fixedGain = true;  // B3..B6: only B2 has a knob
    const AmpBuildResult result = buildAmp(five, cat);
    INFO(result.error);
    REQUIRE(result.ok);
    const AmpDef def = loadBuiltAmp(result);
    const AmpDrawings d = buildDrawings(five, cat);
    checkDrawings(five, result, def, d);  // every R / C anchored with its netlist value, one pot per knob, no `$` left
    CHECK(d.preampSvg.find("pot_volume\"") != std::string::npos);
    for (const char* gone : {"pot_volume2", "pot_clean_gain", "pot_gain4", "pot_gain5", "pot_gain\""}) CHECK(d.preampSvg.find(gone) == std::string::npos);
    for (const char* b : {"B3", "B4", "B5", "B6"}) {
        INFO(b);
        CHECK(d.preampSvg.find(std::string("@R:") + b + "_RFT\"") != std::string::npos);
        CHECK(d.preampSvg.find(std::string("@R:") + b + "_RFB\"") != std::string::npos);
        CHECK(d.preampSvg.find(std::string("res_") + b + "_RFT\"") != std::string::npos);
    }
    // The first stage fixed, the others on knobs: the knob slots go in order to the stages that have one, as in amp.json.
    for (auto& b : five.blocks) b.fixedGain = false;
    five.blocks[1].fixedGain = true;
    const AmpBuildResult first = buildAmp(five, cat);
    INFO(first.error);
    REQUIRE(first.ok);
    const AmpDef firstDef = loadBuiltAmp(first);
    CHECK(firstDef.preamp.knobs[firstDef.knobIndex("volume")].pot.top == "B3_VRT");
    CHECK(firstDef.preamp.knobs[firstDef.knobIndex("gain4")].pot.top == "B6_VRT");
    CHECK_THROWS(firstDef.knobIndex("gain5"));
    checkDrawings(five, first, firstDef, buildDrawings(five, cat));
}

TEST_CASE("every catalogue variant alone draws all its parts") {
    const BlockCatalogue& cat = embeddedBlocks();
    const std::vector<std::pair<std::string, std::string>> defaults{{"input", "high"}, {"gain", "normal"}, {"follower", ""}, {"stack", "marshall"},
                                                                    {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}};
    for (const auto& [kind, unused] : defaults)
        for (const auto* variant : cat.variants(kind)) {
            std::vector<std::pair<std::string, std::string>> blocks;
            for (const auto& [k, id] : defaults) {
                const std::string use = k == kind ? variant->id : id;
                if (!use.empty()) blocks.push_back({k, use});
            }
            const AmpRecipe recipe = recipeOf(cat, "Catalogue " + kind + "/" + variant->id, blocks);
            INFO(recipe.name);
            const AmpBuildResult result = buildAmp(recipe, cat);
            INFO(result.error);
            REQUIRE(result.ok);
            checkDrawings(recipe, result, loadBuiltAmp(result), buildDrawings(recipe, cat));
        }
}
