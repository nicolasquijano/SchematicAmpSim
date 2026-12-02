#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "sas/amp.h"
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
    for (const auto& n : builtGainSlots())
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
        // (1.5 dB: the Super Lead sits at 0.94 dB, close to a 1 dB bound.)
        if (!byPeak.count(id)) CHECK(std::abs(r.outputDb - def.outputDb) < 1.5);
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

// What the old check would see with the gain pots at 0.8: 2 s of silence from power-up (the same knob position as the kick check, but no kick),
// the largest speaker volts in the last half second. The same procedure as the validator's rest check except for the knobs.
double restPeakAtHotPots(const AmpDef& def) {
    FullAmp amp(def, 2.0 * kFs, false, true);
    std::vector<double> knobs;
    for (const auto& k : def.preamp.knobs) knobs.push_back(k.def);
    for (const auto& n : builtGainKnobs(def)) knobs[def.knobIndex(n)] = 0.8;
    amp.setKnobs(knobs, def.power.presenceDefault);
    double peak = 0;
    const std::size_t n = std::size_t(2.0 * 2.0 * kFs);
    for (std::size_t i = 0; i < n; ++i) {
        const double y = amp.process(0.0);
        if (i >= 3 * n / 4) peak = std::max(peak, std::abs(y));
    }
    return peak;
}
TEST_CASE("an amp that squeals once it has been played is refused") {
    // Positive feedback from the second gain stage's output back to the first grid, G1_g behind its 68k stopper (a monolithic build, so the two stages share a netlist)
    // through a resistor RFB: the smaller it is, the more loop gain. The window where the loop gain is just over 1 is only a few percent wide
    // and moves with the blocks, so a sweep of values brackets it instead of one tuned number. Per value the validator's verdict is sorted by its
    // reasons:
    //  - "rest": it squeals with no input at the DEFAULT knobs (step 1, gain pots at their defaults, 0.6);
    //  - "kick": no such reason, but it squeals after a note with every gain pot at 0.8 (step 5);
    //  - "ok": no reason.
    // A "kick" value therefore proves that step 5 refuses something step 1 does not, but NOT that the kick is what does it: step 5 also runs
    // with the pots at 0.8. To separate the two causes the same value is also run for 2 s of silence from power-up with the pots at 0.8 and no
    // kick (restPeakAtHotPots, the validator's rest procedure at the kick's knobs); SAS_SQUEAL_VERBOSE=1 prints it. Measured: every "kick" value
    // (108M and below) already squeals at rest with the pots at 0.8 (0.7 V at 108M, up to 27 V at 30M), and 109M and above are silent both
    // ways. So the cause is the knob position, not the note, and no value of this construction is refused ONLY because of the kick (the old
    // test's "silent for 2 s, squeals once a note has played" window, a sliver below 109M, is not reproducible any more). What the test does
    // assert is that step 5 refuses what the default-knob rest check misses.
    std::map<int, std::string> verdict;  // RFB in megohms -> "ok" / "rest" / "kick"
    std::map<int, double> restHot;       // RFB in megohms -> speaker volts at rest with the pots at 0.8, no kick
    for (int megohms : {400, 200, 130, 125, 120, 115, 110, 109, 108, 107, 106, 105, 100, 95, 90, 80, 60, 30}) {
        AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}}, true);
        def.preamp.netlistText += "\nR RFB G2_c G1_g " + std::to_string(megohms) + "M\n";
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
        restHot[megohms] = restPeakAtHotPots(def);
        if (std::getenv("SAS_SQUEAL_VERBOSE"))
            std::printf("RFB %dM: %s (%zu reasons), 2 s of silence with the pots at 0.8: %.3f V\n", megohms, verdict[megohms].c_str(), r.reasons.size(), restHot[megohms]);
        CHECK(verdict[megohms] != "other");
    }
    CHECK(verdict[400] == "ok");  // well below the threshold (a quarter of the loop gain of the first squealing value)
    CHECK(verdict[200] == "ok");
    CHECK(verdict[30] != "ok");   // far above it
    // At least one value passes the default-knob rest check and is refused by step 5 (the hot pots, then the kick): step 5 catches what step 1 misses.
    bool kickOnly = false;
    for (const auto& [m, v] : verdict) kickOnly = kickOnly || v == "kick";
    CHECK(kickOnly);
    // Why they are caught, as measured: the "kick" values are already loud at rest with the pots at 0.8 (the kick is not needed), the ok ones are
    // quiet there too (no false alarm either way), and so is the strongest feedback (30M) loud there.
    for (const auto& [m, v] : verdict)
        if (v == "ok") CHECK(restHot[m] < 0.2);
    for (const auto& [m, v] : verdict)
        if (v == "kick") CHECK(restHot[m] > 0.2);
    CHECK(restHot[30] > 0.2);
}

// After a note with every gain pot at 0.8 and the tone knobs and master at 0.5 (0.3 s of the validator's hot 0.3 V 220 Hz sine), 2 s of
// silence through the full circuits at 96 kHz: the largest speaker volts in the 0.5 s before the last and in the last 0.5 s, and the
// frequency of what is left in the last 0.5 s (its rising zero crossings: the supply hum is 100 or 120 Hz and its harmonics, a squeal is
// usually far higher). Not the validator's code: a second look at what reaches the output of an amp it passed.
struct AfterNote {
    double before = 0, last = 0, hz = 0;
};
AfterNote afterNote(const AmpDef& def) {
    FullAmp amp(def, 2.0 * kFs, false, true);
    std::vector<double> knobs;
    for (const auto& k : def.preamp.knobs) {
        const bool half = k.name == "bass" || k.name == "middle" || k.name == "treble" || k.name == "master";
        knobs.push_back(half ? 0.5 : k.def);
    }
    for (const auto& n : builtGainKnobs(def)) knobs[def.knobIndex(n)] = 0.8;
    amp.setKnobs(knobs, def.power.presenceDefault);
    const double w = 2.0 * 3.14159265358979 * 220.0 / (2.0 * kFs);
    AfterNote r;
    const std::size_t note = std::size_t(0.3 * 2.0 * kFs), n = note + std::size_t(2.0 * 2.0 * kFs), window = std::size_t(0.5 * 2.0 * kFs);
    std::vector<double> tail;
    for (std::size_t i = 0; i < n; ++i) {
        const double y = amp.process(i < note ? 0.3 * std::sin(w * double(i)) : 0.0);
        if (i >= n - window) {
            r.last = std::max(r.last, std::abs(y));
            tail.push_back(y);
        } else if (i >= n - 2 * window) {
            r.before = std::max(r.before, std::abs(y));
        }
    }
    double mean = 0;
    for (double y : tail) mean += y / double(tail.size());
    int rising = 0;
    for (std::size_t i = 1; i < tail.size(); ++i) rising += tail[i - 1] - mean < 0 && tail[i] - mean >= 0;
    r.hz = double(rising) / 0.5;
    return r;
}

// The Reduced grid (a user amp's edits) against the Full one (saving to the library): fewer positions, the same verdict on a good five-stage
// amp and on a squealing one, in a fraction of the time. SAS_REDUCED_VERBOSE=1 prints the times.
TEST_CASE("the reduced grid validates a built amp in a fraction of the full grid", "[slow]") {
    // The position counts: 3^n for Full; for Reduced all at 0.5, each pot alone at 0.2 and 0.8, all at 0.2, all at 0.8 (each once).
    CHECK(validationGridPositions(5, ValidationMode::Full) == 243);
    CHECK(validationGridPositions(3, ValidationMode::Full) == 27);
    CHECK(validationGridPositions(5, ValidationMode::Reduced) == 13);
    CHECK(validationGridPositions(3, ValidationMode::Reduced) == 9);
    CHECK(validationGridPositions(2, ValidationMode::Reduced) == 7);
    CHECK(validationGridPositions(1, ValidationMode::Reduced) == 3);
    CHECK(validationGridPositions(0, ValidationMode::Reduced) == 1);

    auto timed = [](const AmpDef& def, ValidationMode mode, double& seconds) {
        const auto t0 = std::chrono::steady_clock::now();
        ValidationResult r = validateAmp(def, builtGainKnobs(def), mode);
        seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return r;
    };
    auto reasons = [](const ValidationResult& r) {
        std::string why;
        for (const auto& s : r.reasons) why += "\n  " + s;
        return why;
    };
    // A known-good five-stage amp (the fender stack passes with five stages: the test above) passes both, and Reduced runs 13 positions.
    {
        const AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"gain", "cold"}, {"gain", "hot"}, {"gain", "diodes"}, {"gain", "normal"},
                                        {"stack", "fender"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}});
        double reducedS = 0, fullS = 0;
        const ValidationResult reduced = timed(def, ValidationMode::Reduced, reducedS);
        const ValidationResult full = timed(def, ValidationMode::Full, fullS);
        if (std::getenv("SAS_REDUCED_VERBOSE")) std::printf("five stages: Reduced %.2f s, Full %.2f s\n", reducedS, fullS);
        INFO("Reduced " << reducedS << " s:" << reasons(reduced) << "\nFull " << fullS << " s:" << reasons(full));
        CHECK(reduced.ok);
        CHECK(full.ok);
        CHECK(reduced.gridPositions == 13);
        CHECK(full.gridPositions == 243);
        // The same amp measured the same way: the level and the meters do not depend on the grid.
        CHECK(reduced.outputDb == Catch::Approx(full.outputDb).margin(1e-9));
        CHECK(reduced.probeFullScales == full.probeFullScales);
        CHECK(reducedS < 0.5 * fullS);
    }
    // Three stages, for the timings.
    {
        const AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"gain", "cold"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"},
                                        {"pi", "longtail"}, {"power", "el34x4"}});
        double reducedS = 0, fullS = 0;
        const ValidationResult reduced = timed(def, ValidationMode::Reduced, reducedS);
        const ValidationResult full = timed(def, ValidationMode::Full, fullS);
        if (std::getenv("SAS_REDUCED_VERBOSE")) std::printf("three stages: Reduced %.2f s, Full %.2f s\n", reducedS, fullS);
        INFO("Reduced " << reducedS << " s:" << reasons(reduced) << "\nFull " << fullS << " s:" << reasons(full));
        CHECK(reduced.ok == full.ok);
        CHECK(reduced.gridPositions == 9);
        CHECK(full.gridPositions == 27);
    }
    // The squeal sweep's strongest feedback (30M, it squeals far over the threshold) fails both.
    {
        AmpDef def = buildRecipe({{"input", "high"}, {"gain", "normal"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}}, true);
        def.preamp.netlistText += "\nR RFB G2_c G1_g 30M\n";
        double reducedS = 0, fullS = 0;
        const ValidationResult reduced = timed(def, ValidationMode::Reduced, reducedS);
        const ValidationResult full = timed(def, ValidationMode::Full, fullS);
        INFO("Reduced:" << reasons(reduced) << "\nFull:" << reasons(full));
        CHECK_FALSE(reduced.ok);
        CHECK_FALSE(full.ok);
        CHECK_FALSE(reduced.reasons.empty());
    }
}

// Review focus 3 of the amp builder plan: four and five gain stages (gain pots 4 and 5 on gain4 and gain5) across every stack, the gain
// variants in turn. Each one either passes validation, and then holds no more than its hum after a note with every gain pot at 0.8 (no
// squeal reaches the output), or is refused with reasons in plain words. Measured: every stack passes with four stages; with five, the
// marshall stack is refused (it squeals after a note at 0.8), the others pass. SAS_FIVE_VERBOSE=1 prints each verdict and how long the validation took.
TEST_CASE("five gain stages build, map to gain4 and gain5, and validate or are refused with a reason", "[slow]") {
    const std::vector<std::string> gains{"normal", "cold", "hot", "diodes"};
    for (const char* stack : {"marshall", "fender", "vox", "hiwatt", "baxandall"})
        for (int stages : {4, 5}) {
            std::vector<std::pair<std::string, std::string>> blocks{{"input", "high"}};
            for (int g = 0; g < stages; ++g) blocks.push_back({"gain", gains[std::size_t(g) % gains.size()]});
            for (const auto& b : std::vector<std::pair<std::string, std::string>>{{"stack", stack}, {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}})
                blocks.push_back(b);
            const AmpDef def = buildRecipe(blocks);
            const auto knobs = builtGainKnobs(def);
            INFO(stack << ", " << stages << " gain stages");
            REQUIRE(knobs.size() == std::size_t(stages));
            CHECK(def.preamp.knobs[def.knobIndex("gain4")].pot.top == "G4_VRT");
            if (stages == 5) CHECK(def.preamp.knobs[def.knobIndex("gain5")].pot.top == "G5_VRT");
            else CHECK_THROWS(def.knobIndex("gain5"));

            const auto t0 = std::chrono::steady_clock::now();
            const ValidationResult r = validateAmp(def, knobs);
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::string why;
            for (const auto& s : r.reasons) why += "\n  " + s;
            const AfterNote after = r.ok ? afterNote(def) : AfterNote{};
            if (std::getenv("SAS_FIVE_VERBOSE"))
                std::printf("%-10s %d stages: %s in %.1f s (output_db %.1f, after a note %.3f V, then %.3f V at %.0f Hz)%s\n", stack, stages,
                            r.ok ? "passes" : "refused", seconds, r.outputDb, after.before, after.last, after.hz, why.c_str());
            INFO("validation " << seconds << " s:" << why);
            CHECK((r.ok == r.reasons.empty()));
            for (const auto& s : r.reasons) CHECK(s.size() > 20);  // a reason in words, not a bare code
            // What an amp it passed leaves after the note: under the validator's silence floor (0.2 V), and either tiny, the supply hum
            // (100 Hz: its fundamental; measured 0.004 to 0.186 V, the most with five stages into the vox stack), or dying away. A squeal
            // holds at its own, higher pitch.
            if (r.ok) {
                INFO("after a note " << after.before << " V, then " << after.last << " V at " << after.hz << " Hz");
                CHECK(after.last < 0.2);
                CHECK((after.last < 0.02 || after.hz < 150.0 || after.last < 0.8 * after.before));
            }
        }
}

// Task 14: five gain stages with one knob (the second to fifth fixed) validate on a grid of one pot (3 positions in the Full mode instead of
// 243), so the Full check takes a fraction of the five-knob one. SAS_FIVE_VERBOSE=1 prints both times.
TEST_CASE("five gain stages with one gain knob validate on the grid of one pot", "[slow]") {
    const BlockCatalogue& cat = embeddedBlocks();
    AmpRecipe r;
    r.id = "6f1c2d4e-0000-4000-8000-000000000114";
    r.name = "One knob";
    r.colour = "#a03020";
    r.blocks = {{"I1", "input", "high", 1},   {"G1", "gain", "normal", 1}, {"G2", "gain", "cold", 1},   {"G3", "gain", "hot", 1},
                {"G4", "gain", "diodes", 1}, {"G5", "gain", "normal", 1}, {"S1", "stack", "fender", 1}, {"M1", "master", "volume", 1},
                {"PI1", "pi", "longtail", 1}, {"P1", "power", "el34x4", 1}};
    for (auto& b : r.blocks) b.version = cat.find(b.kind, b.variant, 0)->version;
    auto timed = [&](const AmpRecipe& recipe, ValidationResult& v) {
        const AmpBuildResult b = buildAmp(recipe, cat);
        INFO(b.error);
        REQUIRE(b.ok);
        const AmpDef def = loadBuiltAmp(b);
        const auto t0 = std::chrono::steady_clock::now();
        v = validateAmp(def, builtGainSlots());
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };
    ValidationResult five, one;
    const double fiveSeconds = timed(r, five);
    for (auto& b : r.blocks) b.fixedGain = b.kind == "gain" && b.instance != "G1";
    const double oneSeconds = timed(r, one);
    std::string why;
    for (const auto& s : one.reasons) why += "\n  " + s;
    if (std::getenv("SAS_FIVE_VERBOSE"))
        std::printf("5 stages, fender: 5 knobs %s in %.1f s (%zu positions), 1 knob %s in %.1f s (%zu positions)%s\n", five.ok ? "passes" : "refused",
                    fiveSeconds, five.gridPositions, one.ok ? "passes" : "refused", oneSeconds, one.gridPositions, why.c_str());
    INFO("five knobs " << fiveSeconds << " s, one knob " << oneSeconds << " s:" << why);
    CHECK(five.gridPositions == 243);
    CHECK(one.gridPositions == 3);
    CHECK((one.ok == one.reasons.empty()));
    for (const auto& s : one.reasons) CHECK(s.size() > 20);
    CHECK(oneSeconds < 0.5 * fiveSeconds);
}

TEST_CASE("validateAmp stops soon after its stop predicate says so") {
    const AmpDef def = loadEmbeddedAmp("jcm800_2203");
    // Asked at once: nothing runs.
    int calls = 0;
    ValidationResult r = validateAmp(def, factoryGainKnobs(def), ValidationMode::Full, [&] { return ++calls > 0; });
    CHECK(r.stopped);
    CHECK_FALSE(r.ok);
    CHECK(calls == 1);
    // Asked on the way (every thousand samples or so): it ends a moment after the predicate turns, long before the 1.4 s or more a run takes.
    calls = 0;
    const auto t0 = std::chrono::steady_clock::now();
    r = validateAmp(def, factoryGainKnobs(def), ValidationMode::Full, [&] { return ++calls > 20; });
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    INFO("stopped after " << seconds << " s and " << calls << " questions");
    CHECK(r.stopped);
    CHECK_FALSE(r.ok);
    CHECK(calls == 21);
    CHECK(seconds < 1.0);
}
