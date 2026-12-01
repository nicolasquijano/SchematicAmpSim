#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "sas/amp_blocks.h"
#include "sas/amp_builder.h"
#include "sas/amp_validate.h"
#include "sas/chain.h"
#include "sas/embedded_amps.h"

using namespace sas;

namespace {

constexpr double kFs = 48000.0;

// The gain pots of a factory amp, by name (at most three, as a built amp has): channel volumes, gains and drives, not the masters.
std::vector<std::string> factoryGainKnobs(const AmpDef& def) {
    std::vector<std::string> v;
    for (const auto& k : def.preamp.knobs) {
        const std::string& n = k.name;
        const auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
        bool gain = has("gain") || has("volume") || n.rfind("vol", 0) == 0 || has("_vol") || has("drive") || has("_pre") || n == "ch1" ||
                    n == "ch2" || n == "lead";
        if (has("master")) gain = false;
        if (gain && v.size() < 3) v.push_back(n);
    }
    return v;
}

// The built amp's gain pots, as the builder names them.
std::vector<std::string> builtGainKnobs(const AmpDef& def) {
    std::vector<std::string> v;
    for (const char* n : {"volume", "volume2", "clean_gain"})
        for (const auto& k : def.preamp.knobs)
            if (k.name == n) v.push_back(n);
    return v;
}

AmpDef buildRecipe(const std::vector<std::pair<std::string, std::string>>& blocks, bool monolithic = false) {
    const BlockCatalogue& cat = embeddedBlocks();
    AmpRecipe r;
    r.id = "6f1c2d4e-0000-4000-8000-000000000105";
    r.name = "Validation";
    r.colour = "#a03020";
    std::map<std::string, int> count;
    for (const auto& [kind, id] : blocks) {
        const BlockVariantDef* v = cat.find(kind, id, 0);
        INFO(kind + "/" + id);
        REQUIRE(v != nullptr);
        const std::string prefix = kind == "input" ? "I" : kind == "gain" ? "G" : kind == "stack" ? "S" : kind == "master" ? "M" : kind == "pi" ? "PI" : kind == "power" ? "P" : "F";
        r.blocks.push_back({prefix + std::to_string(++count[prefix]), kind, id, v->version});
    }
    const AmpBuildResult b = buildAmp(r, cat, monolithic);
    INFO(b.error);
    REQUIRE(b.ok);
    return loadBuiltAmp(b);
}

// The loudness test's measure (tests/test_chain.cpp, "every amp and every jack plays at the same loudness at the reference input"): the
// chain at the amp's default knobs, jack 0, a three-sine guitar-like signal of 0.1 V peak, the rms of the second half, in dB.
double chainLevelDb(const AmpDef& def) {
    std::vector<float> in(60000);
    for (std::size_t i = 0; i < in.size(); ++i) {
        const double t = double(i) / kFs, pi = 3.14159265358979;
        in[i] = float(0.1 * (0.6 * std::sin(2 * pi * 110.0 * t) + 0.3 * std::sin(2 * pi * 330.7 * t + 0.4) + 0.1 * std::sin(2 * pi * 1234.5 * t)));
    }
    Chain chain(def, kFs);
    ChainSettings s;
    for (const auto& k : def.preamp.knobs) s.knobs.push_back(k.def);
    for (const auto& k : def.power.knobs) s.powerKnobs.push_back(k.def);
    s.presence = def.power.presenceDefault;
    s.jack = 0;
    chain.snap(s);
    std::vector<float> out(in.size());
    chain.processAmp(in.data(), out.data(), in.size());
    double acc = 0;
    for (std::size_t i = 30000; i < out.size(); ++i) acc += double(out[i]) * out[i];
    return 20.0 * std::log10(std::sqrt(acc / double(out.size() - 30000)));
}

}  // namespace

TEST_CASE("every factory amp passes validation", "[slow]") {
    // The amps the loudness test levels by their peak, not at the reference (tests/test_chain.cpp): their output_db is not the reference trim.
    const std::set<std::string> byPeak = {"lead_c_plus", "jazz_clean_120", "american_5153", "british_dual100", "german_ultra", "afd100", "triplestack_3ch", "orange_or120", "german_fireball"};
    std::size_t checked = 0;
    for (const auto& id : embeddedAmpIds()) {
        const AmpDef def = loadEmbeddedAmp(id);
        if (def.nam) continue;
        const auto gains = factoryGainKnobs(def);
        const ValidationResult r = validateAmp(def, gains);
        std::string why;
        for (const auto& s : r.reasons) why += "\n  " + s;
        INFO(id << " (gain pots " << gains.size() << "): output_db " << r.outputDb << " (amp.json " << def.outputDb << ")" << why);
        CHECK(r.ok);
        CHECK(r.reasons.empty());
        CHECK(std::isfinite(r.outputDb));
        CHECK(r.probeFullScales.size() == def.probes.size());
        // The level method agrees with the factory levelling where the amp was levelled at the reference.
        if (!byPeak.count(id)) CHECK(std::abs(r.outputDb - def.outputDb) < 1.0);
        // Every factory amp sits inside the trim a built amp may take (the backstop against dead amps).
        CHECK(r.outputDb < 60.0);
        ++checked;
    }
    CHECK(checked >= 30);
}

TEST_CASE("a stage with no plate load is refused with a reason") {
    const std::vector<std::pair<std::string, std::string>> blocks{{"input", "high"}, {"gain", "normal"}, {"gain", "normal"}, {"stack", "marshall"},
                                                                  {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}};
    AmpDef def = buildRecipe(blocks);
    // The recipe as built passes.
    const ValidationResult good = validateAmp(def, builtGainKnobs(def));
    {
        std::string why;
        for (const auto& s : good.reasons) why += "\n  " + s;
        INFO("as built:" << why);
        REQUIRE(good.ok);
    }
    // G2's plate resistor open (1 G): the plate has no load and sits at the cathode.
    bool edited = false;
    auto edit = [&](std::string& text) {
        const std::string from = "R G2_RA G2_b G2_p 100k", to = "R G2_RA G2_b G2_p 1G";
        const auto at = text.find(from);
        if (at != std::string::npos) {
            text.replace(at, from.size(), to);
            edited = true;
        }
    };
    edit(def.preamp.netlistText);
    for (auto& s : def.preamp.stages) edit(s.netlistText);
    REQUIRE(edited);
    const ValidationResult bad = validateAmp(def, builtGainKnobs(def));
    std::string why;
    for (const auto& s : bad.reasons) why += "\n  " + s;
    INFO("no plate load:" << why);
    CHECK_FALSE(bad.ok);
    REQUIRE_FALSE(bad.reasons.empty());
    CHECK(why.find("G2") != std::string::npos);  // the reason names the stage
}

TEST_CASE("level matching puts a built amp at the reference") {
    // The reference of the loudness test: the first factory amp, jack 0, with its own trim.
    const double reference = chainLevelDb(loadEmbeddedAmp(embeddedAmpIds().front()));
    // Two normal gain stages, the Marshall stack and the long-tail inverter: about 29 dB under the factory amps, and levelled.
    AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}});
    const double raw = chainLevelDb(def);
    const ValidationResult r = validateAmp(def, builtGainKnobs(def));
    std::string why;
    for (const auto& s : r.reasons) why += "\n  " + s;
    INFO("reference "<< reference << " dB, built amp " << raw << " dB, output_db " << r.outputDb << why);
    CHECK(r.ok);
    const double expected = reference - raw;
    CHECK(std::abs(r.outputDb - expected) < 0.5);
    REQUIRE(r.probeFullScales.size() == def.probes.size());
    applyValidation(def, r);
    CHECK(def.outputDb == r.outputDb);
    for (std::size_t i = 0; i < def.probes.size(); ++i) CHECK(def.probes[i].fullScale == r.probeFullScales[i]);
    CHECK(std::abs(chainLevelDb(def) - reference) < 0.5);
}

TEST_CASE("an amp too quiet for its hum is refused") {
    auto validate = [](const char* power) {
        const AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"stack", "fender"}, {"master", "volume"}, {"pi", "cathodyne"}, {"power", power}});
        return validateAmp(def, builtGainKnobs(def));
    };
    const std::string tooQuiet = "too quiet for its hum: use a hotter gain stage or a long-tail inverter";
    // One gain stage, the Fender stack and the cathodyne into two EL84s: it needs about 53 dB of level, inside the 60 dB backstop, but
    // its supply hum would play far too loud once levelled. The hum floor refuses it on its own.
    {
        const ValidationResult r = validate("el84x2");
        std::string why;
        for (const auto& s : r.reasons) why += "\n  " + s;
        INFO("el84x2: output_db " << r.outputDb << why);
        CHECK(r.outputDb < 60.0);
        CHECK_FALSE(r.ok);
        CHECK(why.find(tooQuiet) != std::string::npos);
        CHECK(why.find("its hum would play at") != std::string::npos);
        CHECK(why.find("dB of level, over the limit") == std::string::npos);
    }
    // The same into four EL34s: about 77 dB under the reference, over the backstop as well as the hum floor.
    {
        const ValidationResult r = validate("el34x4");
        std::string why;
        for (const auto& s : r.reasons) why += "\n  " + s;
        INFO("el34x4: output_db " << r.outputDb << why);
        CHECK_FALSE(r.ok);
        CHECK(why.find(tooQuiet) != std::string::npos);
        CHECK(why.find("its hum would play at") != std::string::npos);
        CHECK(why.find("dB of level, over the limit of 60 dB") != std::string::npos);
    }
}

TEST_CASE("an amp that squeals once it has been played is refused") {
    // Positive feedback from the second gain stage's output back to the first grid (a monolithic build, so the two stages share a netlist)
    // through a resistor RFB: the smaller it is, the more loop gain. The window where the loop gain is just over 1 is only a few percent wide
    // and moves with the blocks, so a sweep of values brackets it instead of one tuned number:
    //  - "rest-silent" is what the old check (2 s of silence at the default knobs, the validator's "with no input at the default knobs"
    //    reason) sees: no such reason. Such an amp can still squeal after a note with the gain pots at 0.8: that is the kick-and-decay check's
    //    own reason ("squeals after a note"), and a value that has only this reason is one the old rest-only check could not refuse;
    //  - a high RFB (little feedback) must be accepted, a low one (a lot) refused, and the sweep must hold at least one rest-silent value that
    //    squeals after a note.
    std::map<int, std::string> verdict;  // RFB in megohms -> "ok", "rest" (squeals at rest), "kick" (silent at rest, squeals after a note)
    for (int megohms : {400, 200, 130, 125, 120, 115, 110, 105, 100, 95, 90, 80, 60, 30}) {
        AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}}, true);
        def.preamp.netlistText += "\nR RFB G2_c G1_in " + std::to_string(megohms) + "M\n";
        const ValidationResult r = validateAmp(def, builtGainKnobs(def));
        std::string why;
        bool atRest = false, afterNote = false;
        for (const auto& s : r.reasons) {
            why += "\n  " + s;
            atRest = atRest || s.find("squeals with no input at the default knobs") != std::string::npos;
            afterNote = afterNote || s.find("squeals after a note") != std::string::npos;
        }
        INFO(megohms << "M:" << why);
        // Whatever the reason, an amp that squeals is never ok, and an amp that is ok has no reason at all.
        CHECK((r.ok == r.reasons.empty()));
        if (atRest || afterNote) CHECK_FALSE(r.ok);
        verdict[megohms] = atRest ? "rest" : afterNote ? "kick" : r.reasons.empty() ? "ok" : "other";
        if (std::getenv("SAS_SQUEAL_VERBOSE")) std::printf("RFB %dM: %s (%zu reasons)%s\n", megohms, verdict[megohms].c_str(), r.reasons.size(), why.c_str());
        CHECK(verdict[megohms] != "other");
    }
    CHECK(verdict[400] == "ok");  // well below the threshold (a tenth of the loop gain)
    CHECK(verdict[200] == "ok");
    CHECK(verdict[30] != "ok");   // far above it
    bool kickOnly = false;
    for (const auto& [m, v] : verdict) kickOnly = kickOnly || v == "kick";
    CHECK(kickOnly);  // at least one value is silent at rest and squeals once a note has played
}