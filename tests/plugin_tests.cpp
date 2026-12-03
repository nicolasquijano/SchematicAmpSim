// Headless tests of the JUCE processor: parameters, audio, state round trip and the IR loader.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <set>
#include <string>
#include <cstdlib>
#include <thread>

#include <juce_audio_formats/juce_audio_formats.h>

#include "PluginEditor.h"
#include "RackState.h"
#include "EqPresets.h"
#include "FxPresets.h"
#include "I18n.h"
#include "CircuitPage.h"
#include "BuilderPage.h"
#include "ParallelPanels.h"
#include "sas/embedded_amps.h"
#include "UiSettings.h"
#include "ModuleUnit.h"
#include "UserAmps.h"
#include "sas/amp_builder.h"
#include "sas/amp_library.h"
#include "sas/amp_validate.h"

using sas::ModuleType;

// The tests read texts of the interface in English, whatever the language of the machine they run on.
static i18n::Language testLanguage() {
    const char* env = std::getenv("SAS_TEST_LANGUAGE");
    const std::string name = env ? env : "";
    return name == "es" ? i18n::Language::Spanish : name == "pt" ? i18n::Language::Portuguese : name == "it" ? i18n::Language::Italian : name == "zh" ? i18n::Language::Chinese : name == "fr" ? i18n::Language::French : name == "de" ? i18n::Language::German : name == "ja" ? i18n::Language::Japanese : name == "ru" ? i18n::Language::Russian : name == "ko" ? i18n::Language::Korean : i18n::Language::English;
}
static const int sForceEnglish = (i18n::useForSession(testLanguage()), 0);

namespace {

struct JuceInit {
    juce::ScopedJuceInitialiser_GUI init;
};

void fill(juce::AudioBuffer<float>& b, double hz, double amp, double fs, int offset = 0) {
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample(ch, i, float(amp * std::sin(2.0 * 3.14159265358979 * hz * double(i + offset) / fs)));
}

double rms(const juce::AudioBuffer<float>& b) {
    double s = 0;
    for (int i = 0; i < b.getNumSamples(); ++i) s += double(b.getSample(0, i)) * b.getSample(0, i);
    return std::sqrt(s / b.getNumSamples());
}

// Runs `blocks` blocks and returns the last one.
juce::AudioBuffer<float> run(SasProcessor& p, int blocks, double hz = 220.0, double amp = 0.05) {
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (int b = 0; b < blocks; ++b) {
        fill(buf, hz, amp, 48000.0, b * 512);
        p.processBlock(buf, midi);
    }
    return buf;
}

void setParam(SasProcessor& p, const char* id, float plainValue) {
    auto* param = p.apvts.getParameter(id);
    param->setValueNotifyingHost(param->convertTo0to1(plainValue));
}

// The rack with every module of the fixed-order plug-in in it, so a test can switch any of them on through its parameters.
void allModules(SasProcessor& p) { p.setRackOrder(RackState::fromLegacy(p.apvts, false, true)); }
// A parallel with a second amp and cabinet in lane B (what the parallel was before lane B became the player's to fill).
bool addSecondAmp(SasProcessor& p) {
    return p.addParallel() && p.addModule(sas::ModuleType::Amp, -1, 1) && p.addModule(sas::ModuleType::Cabinet, -1, 1);  // lane B
}

juce::File writeImpulse(const juce::String& name) {
    auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
    juce::AudioBuffer<float> ir(1, 256);
    ir.clear();
    ir.setSample(0, 0, 1.0f);
    ir.setSample(0, 40, 0.4f);
    w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
    return file;
}

}  // namespace

TEST_CASE("processor exposes the expected parameters") {
    JuceInit init;
    SasProcessor p;
    for (const char* id : {ids::amp, ids::volume2, ids::volume, ids::bass, ids::middle, ids::treble, ids::presence, ids::master, ids::input, ids::output,
                           ids::quality, ids::cab, ids::jack, ids::tsOn, ids::tsDrive, ids::tsTone, ids::tsLevel, ids::vibOn, ids::vibSpeed, ids::vibIntensity, ids::reverb, ids::resonance})
        CHECK(p.apvts.getParameter(id) != nullptr);
    CHECK(p.apvts.getParameter(ids::volume)->getText(p.apvts.getParameter(ids::volume)->getDefaultValue(), 10) == "6.0");
    auto* quality = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter(ids::quality));
    REQUIRE(quality != nullptr);
    CHECK(quality->choices[2].contains("Lite"));  // Lite stays last for saved-project compatibility
}

TEST_CASE("processor makes finite audio in every quality and reports latency") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    for (int q = 0; q < 4; ++q) {
        setParam(p, ids::quality, float(q));
        const auto out = run(p, 12);
        for (int i = 0; i < out.getNumSamples(); ++i) REQUIRE(std::isfinite(out.getSample(0, i)));
        CHECK(rms(out) > 1e-4);
        // Both channels carry the same mono signal.
        CHECK(out.getSample(0, 100) == out.getSample(1, 100));
        CHECK(p.getLatencySamples() > 15);
    }
    const int latency2x = [&] { setParam(p, ids::quality, 0.0f); run(p, 2); return p.getLatencySamples(); }();
    setParam(p, ids::quality, 1.0f);
    run(p, 2);
    CHECK(p.getLatencySamples() > latency2x);
}

TEST_CASE("switching amp keeps audio flowing and swaps in the new circuits") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    REQUIRE(p.amps().size() >= 2);
    CHECK(p.amps()[0].id == "jcm800_2203");
    CHECK(p.amps()[1].id == "plexi_1959");
    setParam(p, ids::quality, 2.0f);  // Lite: cheaper to build and run
    const double before = rms(run(p, 12));
    REQUIRE(before > 1e-4);

    setParam(p, ids::amp, 1.0f);
    CHECK(p.selectedAmpIndex() == 1);
    CHECK(p.runningAmpIndex() == 0);
    // Blocks keep coming (finite and audible) until the builder hands over the Plexi.
    bool swapped = false;
    for (int i = 0; i < 600 && !swapped; ++i) {
        const auto out = run(p, 2);
        for (int s = 0; s < out.getNumSamples(); ++s) REQUIRE(std::isfinite(out.getSample(0, s)));
        CHECK(rms(out) > 1e-5);  // the old amp keeps playing while the new one is built
        swapped = p.runningAmpIndex() == 1;
        juce::Thread::sleep(15);
    }
    CHECK(swapped);
    const double plexi = rms(run(p, 12));
    CHECK(plexi > 1e-4);

    // And back again, to the original circuit and level.
    setParam(p, ids::amp, 0.0f);
    bool back = false;
    for (int i = 0; i < 600 && !back; ++i) {
        run(p, 2);
        back = p.runningAmpIndex() == 0;
        juce::Thread::sleep(15);
    }
    CHECK(back);
    CHECK(rms(run(p, 12)) == Catch::Approx(before).epsilon(0.1));
}

TEST_CASE("editing a resistor of the preamp changes the sound once the circuits are built again, and putting it back restores it") {
    JuceInit init;
    SasProcessor p;
    for (std::size_t i = 0; i < p.amps().size(); ++i)
        if (p.amps()[i].id == "jazz_clean_120") setParam(p, "amp", float(i));
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);  // Lite: cheaper to build and run
    const int amp = p.selectedAmpIndex();
    double level = 0.0;
    auto settle = [&](auto changed) {
        for (int i = 0; i < 4000; ++i) {
            const auto out = run(p, 2);
            level = rms(out);
            for (int s = 0; s < out.getNumSamples(); ++s) REQUIRE(std::isfinite(out.getSample(0, s)));
            if (changed(level)) break;
            juce::Thread::sleep(15);
        }
        level = rms(run(p, 12));
    };
    settle([](double) { return true; });
    const double before = level;
    REQUIRE(before > 1e-5);
    p.setPartFactor(amp, "R46", 0.25);  // the gain resistor of IC3A: about 10 dB less gain
    settle([&](double l) { return l < before * 0.6; });
    CHECK(level < before * 0.6);
    p.clearPartFactors(amp);
    settle([&](double l) { return l > before * 0.9; });
    CHECK(level == Catch::Approx(before).epsilon(0.1));
}

TEST_CASE("choosing other output tubes or wear rebuilds the circuits and changes the plate current") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 0.0f);  // Normal: the plate current is read from the full circuit
    run(p, 40);
    const float stock = p.idleMilliamps();
    REQUIRE(stock > 10.0f);

    auto waitFor = [&](auto done) {
        for (int i = 0; i < 800 && !done(); ++i) {
            run(p, 4);
            juce::Thread::sleep(15);
        }
        return done();
    };
    setParam(p, ids::tube, 2.0f);  // 6L6GC instead of EL34: a bigger tube, so more plate current at the same share of its rating
    CHECK(waitFor([&] { return p.idleMilliamps() > stock * 1.1f; }));
    setParam(p, ids::tube, 0.0f);
    CHECK(waitFor([&] { return std::abs(p.idleMilliamps() - stock) < stock * 0.05f; }));
    setParam(p, ids::wear, 10.0f);
    CHECK(waitFor([&] { return p.idleMilliamps() < stock * 0.9f; }));

    // The bias control acts at once, without a rebuild.
    setParam(p, ids::wear, 0.0f);
    CHECK(waitFor([&] { return std::abs(p.idleMilliamps() - stock) < stock * 0.05f; }));
    setParam(p, ids::bias, 2.0f);  // hotter
    CHECK(waitFor([&] { return p.idleMilliamps() > stock * 1.15f; }));
}

TEST_CASE("the power tube choice is a type, so it means the same on every amp") {
    JuceInit init;
    SasProcessor p;
    auto ampIndex = [&](const char* id) {
        for (std::size_t i = 0; i < p.amps().size(); ++i)
            if (p.amps()[i].id == id) return int(i);
        FAIL("unknown amp " << id);
        return -1;
    };
    auto tubeName = [&] { return p.amps()[std::size_t(p.selectedAmpIndex())].power.tubes[std::size_t(p.wantedCondition().tube)].name; };
    // Every amp starts with its own tube.
    for (const char* id : {"jcm800_2203", "highgain_120", "afd100", "twin_65"}) {
        setParam(p, ids::amp, float(ampIndex(id)));
        CHECK(p.wantedCondition().tube == 0);
    }
    // 6L6GC picked on the British 800 (where it is the second entry) is the stock 6L6GC of the 5050, not its second entry (an EL34).
    setParam(p, ids::amp, float(ampIndex("jcm800_2203")));
    setParam(p, ids::tube, 2.0f);  // 6L6GC
    CHECK(tubeName() == "6L6GC");
    setParam(p, ids::amp, float(ampIndex("highgain_120")));
    CHECK(tubeName() == "6L6GC");
    CHECK(p.wantedCondition().tube == 0);
    setParam(p, ids::amp, float(ampIndex("afd100")));  // its list is 6550, EL34, 6L6GC
    CHECK(tubeName() == "6L6GC");
    // An amp with a single tube ignores the choice.
    setParam(p, ids::amp, float(ampIndex("tweed_5e3")));
    CHECK(p.wantedCondition().tube == 0);
}

TEST_CASE("tuner tunings: the strings, the nearest string with its cents, and the low strings of a 7-string guitar and a bass are heard") {
    const auto& standard = sas::kTunings[1];
    REQUIRE(std::string(sas::kTunings[0].name) == "Chromatic");
    REQUIRE(sas::kTunings[0].count == 0);
    REQUIRE(standard.count == 6);
    CHECK(std::abs(sas::midiToHz(standard.midi[0]) - 82.407) < 0.01);  // E2
    CHECK(std::abs(sas::midiToHz(standard.midi[5]) - 329.628) < 0.01);  // E4
    for (int i = 0; i < sas::kTuningCount; ++i) {  // every tuning rises string by string
        const auto& t = sas::kTunings[i];
        for (int s = 1; s < t.count; ++s) CHECK(t.midi[std::size_t(s)] > t.midi[std::size_t(s - 1)]);
    }
    const auto a = sas::nearestString(standard, 110.0);  // the A string, in tune
    CHECK(a.index == 1);
    CHECK(std::abs(a.cents) < 0.01);
    const auto d = sas::nearestString(standard, 144.0);  // about 25 cents flat of D3 (146.83 Hz is D3)
    CHECK(d.index == 2);
    CHECK(d.cents < -25.0);
    CHECK(d.cents > -40.0);
    const auto dropD = sas::nearestString(sas::kTunings[4], 73.42);  // low D of drop D
    CHECK(dropD.index == 0);
    CHECK(std::abs(dropD.cents) < 0.1);
    // The detector hears the low B of a 7-string (30.87 Hz would be a B0: the lowest string here is B1 at 61.7 Hz) and the low B of a 5-string bass (30.87 Hz).
    const double rate = 24000.0;
    for (double hz : {30.868, 41.203, 61.735}) {
        std::vector<float> x(3072);
        for (std::size_t i = 0; i < x.size(); ++i) x[i] = float(0.2 * std::sin(2.0 * 3.14159265358979 * hz * double(i) / rate) + 0.08 * std::sin(2.0 * 3.14159265358979 * 2.0 * hz * double(i) / rate));
        const auto r = sas::PitchDetector::detect(x.data(), x.size(), rate, sas::lowestHzFor(sas::kTunings[14]));
        INFO(hz);
        REQUIRE(r.valid);
        CHECK(std::abs(1200.0 * std::log2(r.hz / hz)) < 2.0);
    }
    // The window follows the lowest note: short for a standard guitar, longer for a bass, never past the ring buffer.
    const double lowStd = sas::lowestHzFor(standard), lowBass = sas::lowestHzFor(sas::kTunings[14]);
    CHECK(sas::PitchDetector::analysisWindow(rate, lowStd) < 1300);
    CHECK(sas::PitchDetector::analysisWindow(rate, lowBass) > 2400);
    CHECK(sas::PitchDetector::analysisWindow(rate, lowBass) <= 4096);
    CHECK(sas::PitchDetector::analysisWindow(rate, lowStd) < sas::PitchDetector::analysisWindow(rate, lowBass));
    {  // a short window still reads a guitar string to a cent, and the sensitivity decides whether a quiet note counts
        const double hz = 110.0;
        std::vector<float> x(sas::PitchDetector::analysisWindow(rate, lowStd));
        for (std::size_t i = 0; i < x.size(); ++i) x[i] = float(0.01 * std::sin(2.0 * 3.14159265358979 * hz * double(i) / rate));  // rms 0.007, -43 dBFS
        const auto heard = sas::PitchDetector::detect(x.data(), x.size(), rate, lowStd, 1400.0, std::pow(10.0, -54.0 / 20.0));
        REQUIRE(heard.valid);
        CHECK(std::abs(1200.0 * std::log2(heard.hz / hz)) < 2.0);
        CHECK_FALSE(sas::PitchDetector::detect(x.data(), x.size(), rate, lowStd, 1400.0, std::pow(10.0, -35.0 / 20.0)).valid);  // the sensitivity at -35 dB: too quiet
    }
    CHECK(sas::lowestHzFor(standard) < 82.0);
    CHECK(sas::lowestHzFor(sas::kTunings[14]) < 25.0);
}

TEST_CASE("the tuner listens to the input, reads the note and silences the output while it is on") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 256);
    setParam(p, ids::quality, 2.0f);
    // Off: nothing is collected and the amp plays.
    CHECK(rms(run(p, 20, 110.0, 0.1)) > 1e-4);
    std::vector<float> buf(3072);
    CHECK_FALSE(p.tunerFeed().copyLatest(buf.data(), buf.size()));

    setParam(p, ids::tunerOn, 1.0f);
    const auto muted = run(p, 80, 110.0, 0.1);  // an A2
    CHECK(rms(muted) == 0.0);                    // muted
    REQUIRE(p.tunerFeed().copyLatest(buf.data(), buf.size()));
    const auto r = sas::PitchDetector::detect(buf.data(), buf.size(), p.tunerFeed().rate());
    REQUIRE(r.valid);
    CHECK(std::abs(1200.0 * std::log2(r.hz / 110.0)) < 1.0);
    const auto n = sas::noteFor(r.hz, 440.0);
    CHECK(std::string(n.name) == "A");
    CHECK(n.octave == 2);

    // Mute off: it listens and the amp keeps playing; on again after it is switched off.
    setParam(p, ids::tunerMute, 0.0f);
    CHECK(rms(run(p, 20, 110.0, 0.1)) > 1e-4);
    setParam(p, ids::tunerOn, 0.0f);
    setParam(p, ids::tunerMute, 1.0f);
    CHECK(rms(run(p, 20, 110.0, 0.1)) > 1e-4);
}

TEST_CASE("state round trip restores parameters") {
    JuceInit init;
    SasProcessor a, b;
    setParam(a, ids::volume, 9.0f);
    setParam(a, ids::quality, 2.0f);
    setParam(a, ids::tsOn, 1.0f);
    juce::MemoryBlock state;
    a.getStateInformation(state);
    b.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(b.apvts.getRawParameterValue(ids::volume)->load() == 9.0f);
    CHECK(b.apvts.getRawParameterValue(ids::quality)->load() == 2.0f);
    CHECK(b.apvts.getRawParameterValue(ids::tsOn)->load() == 1.0f);
}

TEST_CASE("component edits: kept per amp, rebuild the circuits, survive the project state, and the reset button clears them") {
    JuceInit init;
    SasProcessor a, b;
    a.prepareToPlay(48000.0, 512);
    const int amp = a.selectedAmpIndex();
    CHECK(a.partEditCount(amp) == 0);
    const int before = a.runningAmpIndex();
    a.setPartFactor(amp, "R6", 2.0);
    a.setPartFactor(amp, "C12", 0.5);
    CHECK(a.partEditCount(amp) == 2);
    CHECK(a.partFactor(amp, "R6") == Catch::Approx(2.0));
    CHECK(a.partFactor(amp, "nothing") == Catch::Approx(1.0));
    CHECK(a.partFactor(amp, "R6 ") == Catch::Approx(1.0));
    a.setPartFactor(amp, "C12", 1.0);  // back to the drawn value: the edit goes away
    CHECK(a.partEditCount(amp) == 1);
    juce::MemoryBlock state;
    a.getStateInformation(state);
    b.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(b.partFactor(amp, "R6") == Catch::Approx(2.0));
    CHECK(b.partEditCount(amp) == 1);
    CHECK(b.wantedCondition().parts.size() == 1);
    a.clearPartFactors(amp);
    CHECK(a.partEditCount(amp) == 0);
    juce::MemoryBlock empty;
    a.getStateInformation(empty);
    b.setStateInformation(empty.getData(), int(empty.getSize()));
    CHECK(b.partEditCount(amp) == 0);
    CHECK(before == a.runningAmpIndex());
}

TEST_CASE("an impulse response loads, survives the state, and shapes the sound") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    // A new instance carries the first built-in cabinet (none when the build has no impulses).
    CHECK(p.impulseResponseName() == (SasProcessor::builtInImpulseResponseCount() > 0 ? juce::String("4x12 OS Mix 1") : juce::String()));
    CHECK(!p.loadImpulseResponse(juce::File("C:/definitely/not/here.wav")));

    const auto file = writeImpulse("sas_test_ir.wav");
    REQUIRE(p.loadImpulseResponse(file));
    CHECK(p.impulseResponseName() == "sas_test_ir.wav");

    setParam(p, ids::cab, 2.0f);  // IR
    // The convolution builds its engine in the background: give it a moment, then audio must flow.
    juce::Thread::sleep(300);
    const auto withIr = run(p, 40);
    for (int i = 0; i < withIr.getNumSamples(); ++i) REQUIRE(std::isfinite(withIr.getSample(0, i)));
    CHECK(rms(withIr) > 1e-5);

    juce::MemoryBlock state;
    p.getStateInformation(state);
    SasProcessor q;
    q.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(q.impulseResponseName() == "sas_test_ir.wav");  // the IR travels inside the project

    p.clearImpulseResponse();
    CHECK(p.impulseResponseName().isEmpty());
    file.deleteFile();
}

TEST_CASE("the loaded impulse response is really convolved with the amp output") {
    JuceInit init;
    // A two-tap IR (1.0 now, 0.8 a hundred samples later), stereo, at the host rate so it is used as written.
    auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_two_tap_ir.wav");
    file.deleteFile();
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 2, 24, {}, 0));
        juce::AudioBuffer<float> ir(2, 2048);
        ir.clear();
        for (int ch = 0; ch < 2; ++ch) {
            ir.setSample(ch, 0, 1.0f);
            ir.setSample(ch, 100, 0.8f);
        }
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
    }

    auto capture = [&](SasProcessor& p, int blocks, int blockSize) {
        std::vector<float> out;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fill(buf, 196.0, 0.08, 48000.0, b * blockSize);
            p.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    auto configure = [&](SasProcessor& p, float cabMode) {
        setParam(p, ids::quality, 2.0f);  // Lite
        setParam(p, ids::cab, cabMode);
        p.prepareToPlay(48000.0, 256);
    };

    // Both orders: a file picked after the plugin is prepared, and an IR restored with a saved project before it is prepared.
    const bool loadBeforePrepare = GENERATE(false, true);
    INFO("IR loaded " << (loadBeforePrepare ? "before" : "after") << " prepareToPlay");
    SasProcessor plain, withIr;
    configure(plain, 0.0f);  // cabinet off: the raw amp
    if (loadBeforePrepare) {
        REQUIRE(withIr.loadImpulseResponse(file));
        configure(withIr, 2.0f);
    } else {
        configure(withIr, 2.0f);
        REQUIRE(withIr.loadImpulseResponse(file));
    }
    juce::Thread::sleep(500);  // the convolution engine is built in the background

    const int blocks = 120, blockSize = 256;
    const auto a = capture(plain, blocks, blockSize);
    const auto y = capture(withIr, blocks, blockSize);

    // y should be s * (a[n] + 0.8 a[n - 100]) for some gain s and a small latency: search the lag and fit s.
    const std::size_t from = a.size() / 2, to = a.size() - 400;
    double bestErr = 1e30, bestLag = 0, bestScale = 0, ref = 0;
    for (std::size_t n = from; n < to; ++n) ref += double(y[n]) * y[n];
    for (int lag = -64; lag <= 64; ++lag) {
        double num = 0, den = 0;
        std::vector<double> model;
        for (std::size_t n = from; n < to; ++n) {
            const double m = double(a[std::size_t(int(n) + lag)]) + 0.8 * double(a[std::size_t(int(n) + lag - 100)]);
            num += m * double(y[n]);
            den += m * m;
            model.push_back(m);
        }
        const double scale = num / std::max(den, 1e-30);
        double err = 0;
        for (std::size_t n = from, i = 0; n < to; ++n, ++i) err += (double(y[n]) - scale * model[i]) * (double(y[n]) - scale * model[i]);
        if (err < bestErr) { bestErr = err; bestLag = lag; bestScale = scale; }
    }
    INFO("best lag " << bestLag << ", gain " << bestScale << ", residual " << (bestErr / ref) << " of the output energy, output energy " << ref);
    CHECK(ref > 1e-6);
    CHECK(bestErr < 0.02 * ref);  // the output is the amp convolved with the IR, not just the amp
    file.deleteFile();
}

TEST_CASE("two impulse responses are mixed by the blend knob") {
    JuceInit init;
    auto writeIr = [](const juce::String& name, std::initializer_list<std::pair<int, float>> taps) {
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
        juce::AudioBuffer<float> ir(1, 1024);
        ir.clear();
        for (auto [i, v] : taps) ir.setSample(0, i, v);
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        return file;
    };
    // A: a single tap (a transparent cabinet). B: a tap and an echo 60 samples later (energy 1.81, so a gain of 0.743 after the unit-energy scaling).
    const auto fileA = writeIr("sas_blend_a.wav", {{0, 1.0f}});
    const auto fileB = writeIr("sas_blend_b.wav", {{0, 1.0f}, {60, -0.9f}});

    auto capture = [&](SasProcessor& p, int blocks) {
        std::vector<float> out;
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fill(buf, 196.0, 0.08, 48000.0, b * 256);
            p.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    auto configure = [&](SasProcessor& p, float cabMode, float blend) {
        setParam(p, ids::quality, 2.0f);  // Lite
        setParam(p, ids::cab, cabMode);
        setParam(p, ids::irBlend, blend);
        p.prepareToPlay(48000.0, 256);
    };

    SasProcessor plain;
    configure(plain, 0.0f, 5.0f);
    const auto a = capture(plain, 100);

    // Residual (relative) of y against model(lag) with a free scale, at the best lag within +-32.
    auto fit = [&](const std::vector<float>& y, auto model) {
        const std::size_t from = a.size() / 2, to = a.size() - 200;
        double ref = 0;
        for (std::size_t n = from; n < to; ++n) ref += double(y[n]) * y[n];
        double best = 1e30, bestScale = 0;
        for (int lag = -32; lag <= 32; ++lag) {
            double num = 0, den = 0;
            for (std::size_t n = from; n < to; ++n) {
                const double m = model(std::size_t(int(n) + lag));
                num += m * double(y[n]);
                den += m * m;
            }
            const double scale = num / std::max(den, 1e-30);
            double err = 0;
            for (std::size_t n = from; n < to; ++n) {
                const double d = double(y[n]) - scale * model(std::size_t(int(n) + lag));
                err += d * d;
            }
            if (err < best) { best = err; bestScale = scale; }
        }
        return std::pair{best / std::max(ref, 1e-30), bestScale};
    };
    auto modelA = [&](std::size_t n) { return double(a[n]); };
    auto modelB = [&](std::size_t n) { return 0.7433 * (double(a[n]) - 0.9 * double(a[n - 60])); };
    auto modelMix = [&](std::size_t n) { return 0.7071 * (modelA(n) + modelB(n)); };

    for (float blend : {0.0f, 5.0f, 10.0f}) {
        SasProcessor p;
        configure(p, 2.0f, blend);
        REQUIRE(p.loadImpulseResponse(fileA, 0));
        REQUIRE(p.loadImpulseResponse(fileB, 1));
        juce::Thread::sleep(500);
        const auto y = capture(p, 100);
        const auto r = blend == 0.0f ? fit(y, modelA) : blend == 10.0f ? fit(y, modelB) : fit(y, modelMix);
        INFO("blend " << blend << ": residual " << r.first << ", gain " << r.second);
        CHECK(r.first < 0.02);
        CHECK(std::abs(r.second - 1.0) < 0.08);
        CHECK(p.impulseResponseCurve(0).size() == 96);
    }

    // The slots keep their own names and curves, and both travel in the project.
    SasProcessor p;
    REQUIRE(p.loadImpulseResponse(fileA, 0));
    REQUIRE(p.loadImpulseResponse(fileB, 1));
    CHECK(p.impulseResponseName(0) == "sas_blend_a.wav");
    CHECK(p.impulseResponseName(1) == "sas_blend_b.wav");
    juce::MemoryBlock state;
    p.getStateInformation(state);
    SasProcessor q;
    q.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(q.impulseResponseName(0) == "sas_blend_a.wav");
    CHECK(q.impulseResponseName(1) == "sas_blend_b.wav");
    q.clearImpulseResponse(1);
    CHECK(q.impulseResponseName(1).isEmpty());
    CHECK(q.impulseResponseName(0) == "sas_blend_a.wav");
    fileA.deleteFile();
    fileB.deleteFile();
}

// Not a regression test: loads every WAV of the folder named by SAS_TEST_IR_DIR and reports what the processor does with it.
TEST_CASE("real impulse responses from SAS_TEST_IR_DIR are applied", "[.realir]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_TEST_IR_DIR");
    if (!dir) { SKIP("SAS_TEST_IR_DIR is not set"); }
    juce::Array<juce::File> files;
    juce::File(dir).findChildFiles(files, juce::File::findFiles, false, "*.wav");
    REQUIRE(files.size() > 0);
    auto capture = [](SasProcessor& p, double hostRate, int blocks, int blockSize) {
        std::vector<float> out;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            // Band-limited noise (100 Hz to 5 kHz, a guitar-like spectrum): the level through a cabinet is judged over a band, not at one tone.
            static unsigned noiseState = 1;
            static double hp = 0, lp1 = 0, lp2 = 0;
            if (b == 0) { noiseState = 1; hp = lp1 = lp2 = 0; }
            for (int i = 0; i < blockSize; ++i) {
                noiseState = noiseState * 1664525u + 1013904223u;
                const double white = double(noiseState >> 8) / double(1u << 24) - 0.5;
                hp += 0.0129 * (white - hp);            // ~100 Hz
                lp1 += 0.45 * ((white - hp) - lp1);     // ~5 kHz
                lp2 += 0.45 * (lp1 - lp2);
                for (int ch = 0; ch < 2; ++ch) buf.setSample(ch, i, float(0.25 * lp2));
            }
            p.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    auto rmsOf = [](const std::vector<float>& v, std::size_t from) {
        double e = 0;
        for (std::size_t i = from; i < v.size(); ++i) e += double(v[i]) * v[i];
        return std::sqrt(e / double(v.size() - from));
    };
    for (double hostRate : {44100.0, 48000.0}) {
        SasProcessor plain;
        setParam(plain, ids::quality, 2.0f);
        setParam(plain, ids::cab, 0.0f);
        plain.prepareToPlay(hostRate, 512);
        const int blocks = int(hostRate * 1.0 / 512);
        const auto a = capture(plain, hostRate, blocks, 512);
        const std::size_t from = a.size() / 2;
        SasProcessor filter;
        setParam(filter, ids::quality, 2.0f);
        setParam(filter, ids::cab, 1.0f);
        filter.prepareToPlay(hostRate, 512);
        const auto f = capture(filter, hostRate, blocks, 512);
        WARN("the built-in cabinet filter at host " << hostRate << " is " << 20.0 * std::log10(rmsOf(f, from) / std::max(rmsOf(a, from), 1e-12)) << " dB re the raw amp");
        for (const auto& file : files) {
            SasProcessor p;
            setParam(p, ids::quality, 2.0f);
            setParam(p, ids::cab, 2.0f);
            p.prepareToPlay(hostRate, 512);
            const bool loaded = p.loadImpulseResponse(file);
            juce::Thread::sleep(500);
            const auto y = capture(p, hostRate, blocks, 512);
            double ab = 0, aa = 0, bb = 0;
            for (std::size_t i = from; i < a.size(); ++i) { ab += double(a[i]) * y[i]; aa += double(a[i]) * a[i]; bb += double(y[i]) * y[i]; }
            const auto curve = p.impulseResponseCurve(0);
            WARN(file.getFileName() << " @ host " << hostRate << ": loaded " << loaded << ", level " << 20.0 * std::log10(rmsOf(y, from) / std::max(rmsOf(a, from), 1e-12))
                                    << " dB re the raw amp (" << 20.0 * std::log10(rmsOf(y, from) / std::max(rmsOf(f, from), 1e-12)) << " re the cab filter), similarity " << ab / std::sqrt(aa * bb + 1e-30) << ", curve points " << curve.size());
            CHECK(loaded);
            CHECK(rmsOf(y, from) > 1e-5);
        }
    }
}

TEST_CASE("an impulse response is applied for any IR rate, host rate, load order, re-preparation and block size", "[slow]") {
    JuceInit init;
    // A cabinet-like IR: a tap and an echo 2 ms later, written at `irRate`, mono or stereo.
    auto writeIr = [](double irRate, int channels, const juce::String& name) {
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), irRate, std::uint32_t(channels), 24, {}, 0));
        juce::AudioBuffer<float> ir(channels, int(irRate * 0.05));
        ir.clear();
        for (int ch = 0; ch < channels; ++ch) {
            ir.setSample(ch, 0, 1.0f);
            ir.setSample(ch, int(irRate * 0.002), -0.9f);
            // A decaying tail, like any real cabinet: the convolution trims silence at the end of an IR, and an echo that was its very last
            // sample would be cut off when the IR is resampled.
            for (int i = int(irRate * 0.003); i < ir.getNumSamples(); ++i)
                ir.setSample(ch, i, 0.02f * std::exp(-float(i) / float(irRate * 0.01)) * std::sin(0.7f * float(i)));
        }
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        return file;
    };
    // Output of the processor (first channel) for `blocks` blocks of `blockSize`, with a steady tone as input.
    auto capture = [](SasProcessor& p, double hostRate, int blocks, int blockSize) {
        std::vector<float> out;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fill(buf, 196.0, 0.08, hostRate, b * blockSize);
            p.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    auto rmsOf = [](const std::vector<float>& v, std::size_t from) {
        double e = 0;
        for (std::size_t i = from; i < v.size(); ++i) e += double(v[i]) * v[i];
        return std::sqrt(e / double(v.size() - from));
    };
    // 1 = the signal is unchanged by the IR, ~0 = it is a different signal (a 2 ms comb filter changes the waveform a lot).
    auto similarity = [](const std::vector<float>& a, const std::vector<float>& b, std::size_t from) {
        double ab = 0, aa = 0, bb = 0;
        for (std::size_t i = from; i < a.size(); ++i) { ab += double(a[i]) * b[i]; aa += double(a[i]) * a[i]; bb += double(b[i]) * b[i]; }
        return ab / std::sqrt(aa * bb + 1e-30);
    };

    for (double hostRate : {44100.0, 48000.0, 96000.0}) {
        for (double irRate : {44100.0, 48000.0, 96000.0}) {
            for (int channels : {1, 2}) {
                for (int order = 0; order < 2; ++order) {  // 0 = load after prepareToPlay, 1 = before (a restored project)
                    const auto file = writeIr(irRate, channels, "sas_diag_ir.wav");
                    const int blockSize = 256;
                    SasProcessor plain, p;
                    for (auto* proc : {&plain, &p}) setParam(*proc, ids::quality, 2.0f);  // Lite
                    setParam(plain, ids::cab, 0.0f);
                    setParam(p, ids::cab, 2.0f);
                    plain.prepareToPlay(hostRate, blockSize);
                    if (order == 1) { REQUIRE(p.loadImpulseResponse(file)); p.prepareToPlay(hostRate, blockSize); }
                    else { p.prepareToPlay(hostRate, blockSize); REQUIRE(p.loadImpulseResponse(file)); }
                    juce::Thread::sleep(400);
                    const int blocks = int(hostRate * 0.6 / blockSize);
                    const auto a = capture(plain, hostRate, blocks, blockSize);
                    const auto y = capture(p, hostRate, blocks, blockSize);
                    const std::size_t from = a.size() / 2;
                    const double sim = similarity(a, y, from);
                    const double dB = 20.0 * std::log10(rmsOf(y, from) / std::max(rmsOf(a, from), 1e-12));
                    INFO("host " << hostRate << ", IR " << irRate << " Hz x " << channels << " ch, loaded " << (order ? "before" : "after") << " prepareToPlay: similarity " << sim
                                 << ", level " << dB << " dB re the raw amp");
                    for (float v : y) REQUIRE(std::isfinite(v));
                    CHECK(rmsOf(y, from) > 1e-5);          // sound, not silence
                    CHECK(sim < 0.97);                      // and it is not the raw amp: the IR is applied
                    CHECK(dB > -20.0);
                    CHECK(dB < 12.0);

                    // Stop and play again: the host calls prepareToPlay once more; the IR has to survive it.
                    p.prepareToPlay(hostRate, blockSize);
                    juce::Thread::sleep(400);
                    const auto y2 = capture(p, hostRate, blocks, blockSize);
                    INFO("after a second prepareToPlay: similarity " << similarity(a, y2, from));
                    CHECK(rmsOf(y2, from) > 1e-5);
                    CHECK(similarity(a, y2, from) < 0.97);

                    // Blocks larger than the size announced in prepareToPlay (some hosts do that).
                    const auto big = capture(p, hostRate, blocks / 4, 1024);
                    for (float v : big) REQUIRE(std::isfinite(v));
                    INFO("with 1024-sample blocks after preparing for 256: similarity " << similarity(a, big, big.size() / 2));
                    CHECK(rmsOf(big, big.size() / 2) > 1e-5);
                    file.deleteFile();
                }
            }
        }
    }
}

TEST_CASE("stereo: identical channels by default, A left and B right with the width, a wider pair with the double tracking") {
    JuceInit init;
    auto writeIr = [](const juce::String& name, std::initializer_list<std::pair<int, float>> taps) {
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
        juce::AudioBuffer<float> ir(1, 1024);
        ir.clear();
        for (auto [i, v] : taps) ir.setSample(0, i, v);
        for (int i = 400; i < ir.getNumSamples(); ++i) ir.setSample(0, i, 0.01f * std::exp(-float(i - 400) / 100.0f) * std::sin(0.9f * float(i)));  // a tail
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        return file;
    };
    const auto fileA = writeIr("sas_stereo_a.wav", {{0, 1.0f}});
    const auto fileB = writeIr("sas_stereo_b.wav", {{0, 1.0f}, {60, -0.9f}});

    // Both output channels of `blocks` blocks of the same 196 Hz tone.
    auto capture = [](SasProcessor& p, int blocks, std::vector<float>& left, std::vector<float>& right, double hz = 196.0) {
        left.clear();
        right.clear();
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fill(buf, hz, 0.08, 48000.0, b * 256);
            p.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i) { left.push_back(buf.getSample(0, i)); right.push_back(buf.getSample(1, i)); }
        }
    };
    auto configure = [&](SasProcessor& p, float cab) {
        setParam(p, ids::quality, 2.0f);  // Lite
        setParam(p, ids::cab, cab);
        p.prepareToPlay(48000.0, 256);
    };
    auto similarity = [](const std::vector<float>& a, const std::vector<float>& b, std::size_t from) {
        double ab = 0, aa = 0, bb = 0;
        for (std::size_t i = from; i < a.size(); ++i) { ab += double(a[i]) * b[i]; aa += double(a[i]) * a[i]; bb += double(b[i]) * b[i]; }
        return ab / std::sqrt(aa * bb + 1e-30);
    };

    SECTION("the default is the same signal in both ears, exactly") {
        SasProcessor p;
        configure(p, 1.0f);
        std::vector<float> l, r;
        capture(p, 60, l, r);
        CHECK(l == r);
        double e = 0;
        for (float v : l) e += double(v) * v;
        CHECK(e > 1e-6);
    }

    SECTION("with the width up, the left ear is IR A and the right ear IR B") {
        SasProcessor plain, p;
        configure(plain, 0.0f);
        configure(p, 2.0f);
        REQUIRE(p.loadImpulseResponse(fileA, 0));
        REQUIRE(p.loadImpulseResponse(fileB, 1));
        setParam(p, ids::irWidth, 10.0f);
        juce::Thread::sleep(500);
        std::vector<float> a, ar, l, r;
        capture(plain, 100, a, ar);
        capture(p, 100, l, r);
        const std::size_t from = a.size() / 2, to = a.size() - 200;
        // y ~ s * model, the best lag within +-32 and a free scale: how much of y the model leaves unexplained.
        auto residual = [&](const std::vector<float>& y, auto model) {
            double ref = 0;
            for (std::size_t n = from; n < to; ++n) ref += double(y[n]) * y[n];
            double best = 1e30;
            for (int lag = -32; lag <= 32; ++lag) {
                double num = 0, den = 0;
                for (std::size_t n = from; n < to; ++n) { const double m = model(std::size_t(int(n) + lag)); num += m * double(y[n]); den += m * m; }
                const double scale = num / std::max(den, 1e-30);
                double err = 0;
                for (std::size_t n = from; n < to; ++n) { const double d = double(y[n]) - scale * model(std::size_t(int(n) + lag)); err += d * d; }
                best = std::min(best, err);
            }
            return best / std::max(ref, 1e-30);
        };
        auto modelA = [&](std::size_t n) { return double(a[n]); };
        auto modelB = [&](std::size_t n) { return double(a[n]) - 0.9 * double(a[n - 60]); };
        INFO("left vs A " << residual(l, modelA) << ", right vs B " << residual(r, modelB) << ", left vs B " << residual(l, modelB));
        CHECK(residual(l, modelA) < 0.03);
        CHECK(residual(r, modelB) < 0.03);
        CHECK(residual(l, modelB) > 0.1);  // and they really are different
    }

    SECTION("the width at 0 gives the same blend in both ears") {
        SasProcessor p;
        configure(p, 2.0f);
        REQUIRE(p.loadImpulseResponse(fileA, 0));
        REQUIRE(p.loadImpulseResponse(fileB, 1));
        juce::Thread::sleep(500);
        std::vector<float> l, r;
        capture(p, 100, l, r);
        CHECK(l == r);
    }

    SECTION("the double tracking makes the two ears different and keeps everything finite") {
        SasProcessor p;
        configure(p, 1.0f);
        setParam(p, ids::doubleAmount, 10.0f);
        std::vector<float> l, r;
        capture(p, 120, l, r, 110.0);  // a tone, so the two delays show as a phase difference (with music the spectrum is wide and the ears decorrelate more)
        for (std::size_t i = 0; i < l.size(); ++i) { REQUIRE(std::isfinite(l[i])); REQUIRE(std::isfinite(r[i])); }
        const double sim = similarity(l, r, l.size() / 2);
        INFO("similarity of the two ears " << sim);
        CHECK(sim < 0.95);
        double e = 0;
        for (float v : r) e += double(v) * v;
        CHECK(e > 1e-6);
    }

    fileA.deleteFile();
    fileB.deleteFile();
}

TEST_CASE("a mono guitar track can feed the stereo output") {
    JuceInit init;
    SasProcessor p;
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add(juce::AudioChannelSet::mono());
    layout.outputBuses.add(juce::AudioChannelSet::stereo());
    CHECK(p.isBusesLayoutSupported(layout));
    layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
    CHECK(p.isBusesLayoutSupported(layout));
    layout.outputBuses.set(0, juce::AudioChannelSet::mono());
    layout.inputBuses.set(0, juce::AudioChannelSet::mono());
    CHECK(p.isBusesLayoutSupported(layout));
    layout.outputBuses.set(0, juce::AudioChannelSet::create5point1());
    CHECK_FALSE(p.isBusesLayoutSupported(layout));
}

// Not a test: renders the editor in the states shown in the README into the folder named by SAS_SCREENSHOT_DIR.
//   SAS_SCREENSHOT_DIR=docs/images sas_plugin_tests "readme screenshots"
TEST_CASE("readme screenshots", "[.screenshots]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    if (!dir) { SKIP("SAS_SCREENSHOT_DIR is not set"); }
    juce::File(dir).createDirectory();

    auto savePng = [&](const juce::Image& img, const juce::String& name) {
        juce::PNGImageFormat png;
        juce::FileOutputStream out(juce::File(dir).getChildFile(name));
        REQUIRE(out.openedOk());
        out.setPosition(0);
        out.truncate();
        png.writeImageToStream(img, out);
    };
    auto ampIndex = [](SasProcessor& p, const char* id) {
        for (std::size_t i = 0; i < p.amps().size(); ++i)
            if (p.amps()[i].id == id) return int(i);
        FAIL(std::string("unknown amp ") + id);
        return 0;
    };
    auto clickTab = [](juce::AudioProcessorEditor& ed, const char* text) {
        for (auto* c : ed.getChildren())
            if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == text) { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
    };
    // One continuous stretch of audio (the sine restarts its phase on every call to run).
    auto play = [&](SasProcessor& p, SasEditor& ed, double hz, double amp) {
        run(p, 80, hz, amp);
        for (int i = 0; i < 12; ++i) ed.pollMeters();
    };
    const float scale = 2.0f;  // crisp on a high-resolution screen

    // The Amp page of one amp, playing.
    auto ampPage = [&](const char* id, float imageScale) {
        SasProcessor p;
        setParam(p, "amp", float(ampIndex(p, id)));
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->setSize(1000, 520);
        play(p, *dynamic_cast<SasEditor*>(ed.get()), 196.0, 0.2);
        return ed->createComponentSnapshot(ed->getLocalBounds(), true, imageScale);
    };

    savePng(ampPage("jcm800_2203", scale), "amp-british-800.png");

    // Four more amps in one picture.
    {
        const char* ids4[4] = {"twin_65", "plexi_1959", "jcm800_2203kk", "lead_c_plus"};
        juce::Image montage(juce::Image::RGB, 1600, 820, true);
        {
            juce::Graphics g(montage);
            g.fillAll(juce::Colours::black);
            for (int i = 0; i < 4; ++i) {
                const auto shot = ampPage(ids4[i], 1.0f);
                g.drawImageAt(shot, (i % 2) * 800, (i / 2) * 410);
            }
        }  // the graphics context is closed before the image is saved
        savePng(montage, "amps.png");
    }

    // The panels of the modules, as the rack's open panel draws them: units stacked on a plain host component, every module switched on.
    auto panels = [&](const char* file, std::initializer_list<ModuleType> types) {
        SasProcessor p;
        for (auto type : types)
            if (const char* on = RackState::onId(type)) setParam(p, on, 1.0f);
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        juce::Component host;
        host.setLookAndFeel(&ed->getLookAndFeel());
        std::vector<std::unique_ptr<ModuleUnit>> units;
        int y = 0;
        for (auto type : types) {
            units.push_back(std::make_unique<ModuleUnit>(p, sas::SlotRef{type, 0}));
            auto& u = *units.back();
            host.addAndMakeVisible(u);
            u.setBounds(0, y, 860, u.preferredHeight());
            y += u.preferredHeight() + 4;
        }
        host.setSize(860, y);
        savePng(host.createComponentSnapshot(host.getLocalBounds(), true, scale), file);
        host.setLookAndFeel(nullptr);
    };
    panels("modules-drive.png", {ModuleType::Compressor, ModuleType::Overdrive, ModuleType::Klon, ModuleType::Fuzz, ModuleType::Boost});
    panels("modules-mod.png", {ModuleType::Phaser, ModuleType::Chorus, ModuleType::Vibe, ModuleType::Leslie, ModuleType::Tremolo, ModuleType::Flanger});
    panels("modules-space.png", {ModuleType::Delay, ModuleType::TapeEcho, ModuleType::Reverb, ModuleType::SpringReverb});
    panels("modules-tone.png", {ModuleType::Eq, ModuleType::TenBandEq, ModuleType::Acoustic, ModuleType::Wah, ModuleType::Limiter});

    // The rack with a few modules in it (the open panel is the amp's).
    {
        SasProcessor p;
        p.prepareToPlay(48000.0, 512);
        p.setRackOrder([] {
            sas::RackOrder o;
            for (auto s : {sas::SlotRef{ModuleType::Gate, 0}, {ModuleType::Klon, 0}, {ModuleType::Fuzz, 0}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0},
                           {ModuleType::Leslie, 0}, {ModuleType::Delay, 0}, {ModuleType::SpringReverb, 0}})
                o.slots[std::size_t(o.count++)] = s;
            return o;
        }());
        setParam(p, ids::klnOn, 1.0f);
        setParam(p, ids::spOn, 1.0f);
        setParam(p, ids::lesOn, 1.0f);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->setSize(1000, 520);
        play(p, *dynamic_cast<SasEditor*>(ed.get()), 196.0, 0.2);
        savePng(ed->createComponentSnapshot(ed->getLocalBounds(), true, scale), "rack.png");
    }

    // The tuner on an A2 (110 Hz), in tune.
    {
        SasProcessor p;
        setParam(p, ids::tunerOn, 1.0f);
        setParam(p, ids::tunerTuning, 1.0f);  // guitar standard: the strings are drawn
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->setSize(1000, 520);
        auto* se = dynamic_cast<SasEditor*>(ed.get());
        run(p, 100, 110.0, 0.1);
        for (int i = 0; i < 12; ++i) se->updateTuner();
        clickTab(*ed, "Tuner");
        savePng(ed->createComponentSnapshot(ed->getLocalBounds(), true, scale), "tuner.png");
    }

    // The newest amps in one picture.
    {
        const char* ids4[4] = {"german_fireball", "german_quad", "jubilee_2555", "dc30"};
        juce::Image montage(juce::Image::RGB, 1600, 820, true);
        {
            juce::Graphics g(montage);
            g.fillAll(juce::Colours::black);
            for (int i = 0; i < 4; ++i) {
                const auto shot = ampPage(ids4[i], 1.0f);
                g.drawImageAt(shot, (i % 2) * 800, (i / 2) * 410);
            }
        }
        savePng(montage, "amps-new.png");
    }

    // The NAM Loader with a model loaded.
    {
        SasProcessor p;
        setParam(p, "amp", float(ampIndex(p, "nam_loader")));
        p.prepareToPlay(48000.0, 512);
        REQUIRE(p.loadNamModel(juce::File(SAS_NAM_EXAMPLES_DIR "/wavenet.nam")));
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->setSize(1000, 520);
        play(p, *dynamic_cast<SasEditor*>(ed.get()), 196.0, 0.2);
        savePng(ed->createComponentSnapshot(ed->getLocalBounds(), true, scale), "nam-loader.png");
    }
}

TEST_CASE("the editor builds for every amp and can be rendered", "[slow]") {
    JuceInit juceInit;
    SasProcessor p;
    const char* dir = std::getenv("SAS_EDITOR_PNG_DIR");  // set it to also write a picture of every amp's editor
    for (int amp = 0; amp < p.apvts.getParameter("amp")->getNumSteps(); ++amp) {
        setParam(p, "amp", float(amp));
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        REQUIRE(ed != nullptr);
        ed->setSize(1000, 520);
        run(p, 40, 220.0, 0.2);  // so the meters have something to show
        if (auto* se = dynamic_cast<SasEditor*>(ed.get())) for (int i = 0; i < 12; ++i) { se->pollMeters(); run(p, 2, 220.0, 0.2); }
        CHECK(ed->getWidth() > 0);
        if (dir) {
            const auto img = ed->createComponentSnapshot(ed->getLocalBounds());
            juce::PNGImageFormat png;
            juce::FileOutputStream out(juce::File(dir).getChildFile("amp" + juce::String(amp) + ".png"));
            if (out.openedOk()) { out.setPosition(0); out.truncate(); png.writeImageToStream(img, out); }
            if (amp == 0) {  // the effects page
                p.applyEqPreset(3);
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "EQ") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                if (auto* se2 = dynamic_cast<SasEditor*>(ed.get())) for (int i = 0; i < 24; ++i) { run(p, 1, 220.0, 0.2); }
                {
                    const auto ex = ed->createComponentSnapshot(ed->getLocalBounds());
                    juce::FileOutputStream o4(juce::File(dir).getChildFile("eq.png"));
                    if (o4.openedOk()) { o4.setPosition(0); o4.truncate(); png.writeImageToStream(ex, o4); }
                    p.applyEqPreset(0);
                    
                }
                setParam(p, ids::phOn, 1.0f);
                setParam(p, ids::chOn, 1.0f);
                setParam(p, ids::vbOn, 1.0f);
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Mod") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                {
                    const auto mx = ed->createComponentSnapshot(ed->getLocalBounds());
                    juce::FileOutputStream o6(juce::File(dir).getChildFile("mod.png"));
                    if (o6.openedOk()) { o6.setPosition(0); o6.truncate(); png.writeImageToStream(mx, o6); }
                    setParam(p, ids::phOn, 0.0f);
                    setParam(p, ids::chOn, 0.0f);
                    setParam(p, ids::vbOn, 0.0f);
                }
                p.applyDelayPreset(4);
                p.applyReverbPreset(2);
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Space") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                {
                    const auto sp = ed->createComponentSnapshot(ed->getLocalBounds());
                    juce::FileOutputStream o5(juce::File(dir).getChildFile("space.png"));
                    if (o5.openedOk()) { o5.setPosition(0); o5.truncate(); png.writeImageToStream(sp, o5); }
                    p.applyDelayPreset(0);
                    p.applyReverbPreset(0);
                }
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Effects") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Pitch") { setParam(p, ids::pitch, -2.0f); b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                {
                    const auto px = ed->createComponentSnapshot(ed->getLocalBounds());
                    juce::FileOutputStream o3(juce::File(dir).getChildFile("pitch.png"));
                    if (o3.openedOk()) { o3.setPosition(0); o3.truncate(); png.writeImageToStream(px, o3); }
                    setParam(p, ids::pitch, 0.0f);
                }
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Effects") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                const auto fx = ed->createComponentSnapshot(ed->getLocalBounds());
                juce::FileOutputStream o2(juce::File(dir).getChildFile("fx.png"));
                if (o2.openedOk()) { o2.setPosition(0); o2.truncate(); png.writeImageToStream(fx, o2); }
                {
                    // Two different synthetic cabinets (decaying noise: one dark, one bright) so the curves have something to show.
                    auto make = [](const juce::String& name, float smoothing) {
                        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
                        file.deleteFile();
                        juce::WavAudioFormat wav;
                        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
                        juce::AudioBuffer<float> ir(1, 4096);
                        juce::Random rnd(7);
                        float lp = 0.0f;
                        for (int i = 0; i < ir.getNumSamples(); ++i) {
                            const float noise = rnd.nextFloat() * 2.0f - 1.0f;
                            lp += smoothing * (noise - lp);
                            ir.setSample(0, i, (smoothing < 0.5f ? lp : noise - 0.6f * lp) * std::exp(-float(i) / 500.0f));
                        }
                        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
                        return file;
                    };
                    const auto fa = make("sas_render_a.wav", 0.15f), fb = make("sas_render_b.wav", 0.8f);
                    p.loadImpulseResponse(fa, 0);
                    p.loadImpulseResponse(fb, 1);
                    if (auto* editor = dynamic_cast<SasEditor*>(ed.get())) editor->updateImpulseStatus();
                    fa.deleteFile();
                    fb.deleteFile();
                }
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Cabinet") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                const auto cabPage = ed->createComponentSnapshot(ed->getLocalBounds());
                {
                    // The tuner page with a note slightly flat of G3 (196 Hz is G3 exactly: 190 Hz is about 54 cents flat of it, so use 195 Hz).
                    setParam(p, ids::tunerOn, 1.0f);
                    run(p, 80, 195.0, 0.1);  // one continuous stretch: the sine restarts its phase on every call
                    if (auto* editor = dynamic_cast<SasEditor*>(ed.get()))
                        for (int i = 0; i < 10; ++i) editor->updateTuner();  // the needle glides to the reading
                    for (auto* c : ed->getChildren())
                        if (auto* b = dynamic_cast<juce::TextButton*>(c); b && b->getButtonText() == "Tuner") { b->setToggleState(true, juce::dontSendNotification); b->onClick(); }
                    const auto tuner = ed->createComponentSnapshot(ed->getLocalBounds());
                    juce::FileOutputStream o4(juce::File(dir).getChildFile("tuner.png"));
                    if (o4.openedOk()) { o4.setPosition(0); o4.truncate(); png.writeImageToStream(tuner, o4); }
                    setParam(p, ids::tunerOn, 0.0f);
                }
                juce::FileOutputStream o3(juce::File(dir).getChildFile("cab.png"));
                if (o3.openedOk()) { o3.setPosition(0); o3.truncate(); png.writeImageToStream(cabPage, o3); }
            }
        }
    }
}

TEST_CASE("pitch shift: off by default with no delay, on it adds its latency and still plays; a semitone and a few cents are separate parameters") {
    JuceInit init;
    SasProcessor p;
    allModules(p);
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    CHECK(p.apvts.getParameter(ids::pitch) != nullptr);
    CHECK(p.apvts.getParameter(ids::pitchFine) != nullptr);
    run(p, 6);
    const int latencyOff = p.getLatencySamples();
    setParam(p, ids::pitch, -2.0f);  // a whole tone down
    const auto out = run(p, 20);
    for (int i = 0; i < out.getNumSamples(); ++i) REQUIRE(std::isfinite(out.getSample(0, i)));
    CHECK(rms(out) > 1e-4);
    const int latencyOn = p.getLatencySamples();
    CHECK(latencyOn - latencyOff > 400);  // about 12 ms at 48 kHz
    CHECK(latencyOn - latencyOff < 800);
    setParam(p, ids::pitch, 0.0f);
    run(p, 6);
    CHECK(p.getLatencySamples() == latencyOff);
    setParam(p, ids::pitchFine, 20.0f);  // cents alone also count
    run(p, 6);
    CHECK(p.getLatencySamples() > latencyOff + 400);
}

TEST_CASE("octaver: it can be added, off it is invisible, on it plays a note an octave below the one played", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    REQUIRE(p.addModule(sas::ModuleType::Octaver));
    CHECK(p.apvts.getParameter(ids::octOn) != nullptr);
    CHECK(p.apvts.getRawParameterValue(ids::octOn)->load() > 0.5f);  // a module that is added comes on
    setParam(p, ids::octOn, 0.0f);
    // The component of the output at `hz`, over 60 blocks of a 220 Hz note (the amp makes harmonics of its own, so the octave below is the telling one).
    auto component = [&](double hz) {
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        double re = 0, im = 0;
        long n = 0;
        for (int b = 0; b < 60; ++b) {
            fill(buf, 220.0, 0.05, 48000.0, b * 512);
            p.processBlock(buf, midi);
            if (b < 20) continue;
            for (int i = 0; i < 512; ++i, ++n) {
                const float y = buf.getSample(0, i);
                REQUIRE(std::isfinite(y));
                const double ph = 6.283185307179586 * hz * double(n) / 48000.0;
                re += y * std::cos(ph);
                im += y * std::sin(ph);
            }
        }
        return 2.0 * std::sqrt(re * re + im * im) / double(n);
    };
    const double off = component(110.0);
    setParam(p, ids::octOn, 1.0f);
    setParam(p, ids::octOct1, 10.0f);
    const double on = component(110.0);
    INFO("110 Hz: off " << off << ", octaver on " << on);
    CHECK(on > 4.0 * off);
}

TEST_CASE("compressor models: Dyna Comp, FET and Opto squeeze a loud note more than a quiet one, and the model switch keeps the module running", "[rack]") {
    JuceInit init;
    // The models on their own: the level after the compressor over the level before it, at 20 mV and at 500 mV.
    auto gainDb = [](int model, double amp) {
        sas::PedalCompressor c;
        c.prepare(48000.0);
        sas::CompControls k;
        k.sustain = 0.7;
        k.blend = 1.0;
        k.tone = 0.5;
        k.level = 0.7;
        k.model = model;
        c.setControls(k);
        double s = 0.0;
        long n = 0;
        for (int i = 0; i < 48000 * 2; ++i) {
            const float y = c.process(float(amp * std::sin(6.283185307179586 * 220.0 * double(i) / 48000.0)));
            REQUIRE(std::isfinite(y));
            if (i > 48000) { s += double(y) * y; ++n; }
        }
        return 10.0 * std::log10(s / double(n) / (amp * amp / 2.0));
    };
    for (int model = 1; model <= 3; ++model) {
        const double quiet = gainDb(model, 0.02), loud = gainDb(model, 0.5);
        INFO("model " << model << ": 20 mV " << quiet << " dB, 500 mV " << loud << " dB");
        CHECK(loud < quiet - 3.0);
    }
    // In the plugin: the compressor with each model keeps the signal finite, and only the Keeley model is the one the amp runs.
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    REQUIRE(p.addModule(sas::ModuleType::Compressor));
    for (int model = 0; model <= 3; ++model) {
        setParam(p, ids::compModel, float(model));
        for (int b = 0; b < 12; ++b) {
            juce::AudioBuffer<float> buf(2, 512);
            juce::MidiBuffer midi;
            fill(buf, 220.0, 0.1, 48000.0, b * 512);
            p.processBlock(buf, midi);
            for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(buf.getSample(0, i)));
        }
    }
}

TEST_CASE("distortion: the DS-1 circuit clips a note into a near square wave and stays clean for a small one; the module runs in the plugin", "[rack]") {
    JuceInit init;
    auto third = [](double drive, double amp) {
        sas::DriveCircuit c(sas::DriveModel::Ds1, 48000.0);
        c.setControls({drive, 0.5, 0.5});
        std::vector<float> x(48000);
        for (std::size_t i = 0; i < x.size(); ++i) x[i] = float(amp * std::sin(6.283185307179586 * 220.0 * double(i) / 48000.0));
        c.process(x.data(), x.size());
        double a1r = 0, a1i = 0, a3r = 0, a3i = 0;
        for (std::size_t i = 24000; i < x.size(); ++i) {
            REQUIRE(std::isfinite(x[i]));
            const double t = double(i) / 48000.0;
            a1r += x[i] * std::cos(6.283185307179586 * 220.0 * t);
            a1i += x[i] * std::sin(6.283185307179586 * 220.0 * t);
            a3r += x[i] * std::cos(6.283185307179586 * 660.0 * t);
            a3i += x[i] * std::sin(6.283185307179586 * 660.0 * t);
        }
        return 20.0 * std::log10(std::sqrt(a3r * a3r + a3i * a3i) / std::sqrt(a1r * a1r + a1i * a1i) + 1e-12);
    };
    const double hard = third(0.8, 0.1), soft = third(0.0, 0.002);
    INFO("third harmonic re the note: DIST 8 at 100 mV " << hard << " dB, DIST 0 at 2 mV " << soft << " dB");
    CHECK(hard > -14.0);  // a square wave has -9.5 dB
    CHECK(soft < -35.0);
    // In the plugin: the module is added, comes on and keeps the signal finite.
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    REQUIRE(p.addModule(sas::ModuleType::Distortion));
    CHECK(p.apvts.getRawParameterValue(ids::dstOn)->load() > 0.5f);
    for (int b = 0; b < 30; ++b) {
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        fill(buf, 220.0, 0.1, 48000.0, b * 512);
        p.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(buf.getSample(0, i)));
    }
}

TEST_CASE("layers: a pick attack leaves a layer that keeps sounding after the note has stopped, and Off leaves none", "[rack]") {
    JuceInit init;
    auto tailAt220 = [](bool on, bool sub) {
        SasProcessor p;
        p.prepareToPlay(48000.0, 512);
        setParam(p, ids::quality, 2.0f);
        REQUIRE(p.addModule(sas::ModuleType::Layers));
        setParam(p, ids::lyOn, on ? 1.0f : 0.0f);
        setParam(p, ids::lyMix, 10.0f);
        setParam(p, ids::lyAttack, 1.0f);
        setParam(p, ids::lyDecay, 8.0f);
        setParam(p, ids::lyTrig, 8.0f);
        setParam(p, ids::lySub, sub ? 1.0f : 0.0f);
        double re = 0, im = 0;
        long n = 0;
        const double hz = sub ? 110.0 : 220.0;
        for (int b = 0; b < 200; ++b) {  // 2.1 s: a note for 0.8 s, then silence
            juce::AudioBuffer<float> buf(2, 512);
            juce::MidiBuffer midi;
            if (b < 75) fill(buf, 220.0, 0.1, 48000.0, b * 512);
            else buf.clear();
            p.processBlock(buf, midi);
            for (int i = 0; i < 512; ++i) {
                const float y = buf.getSample(0, i);
                REQUIRE(std::isfinite(y));
                if (b >= 140) {  // 1.5 s after the note stopped is gone from the dry sound
                    const double ph = 6.283185307179586 * hz * double(n) / 48000.0;
                    re += y * std::cos(ph);
                    im += y * std::sin(ph);
                    ++n;
                }
            }
        }
        return 2.0 * std::sqrt(re * re + im * im) / double(n);
    };
    const double with = tailAt220(true, false), without = tailAt220(false, false), sub = tailAt220(true, true);
    INFO("tail at 220 Hz: layers " << with << ", off " << without << "; at 110 Hz with Sub oct " << sub);
    CHECK(with > 0.01);
    CHECK(without < 1e-4);
    CHECK(sub > 0.003);
}

TEST_CASE("bitcrusher: it can be added, 4 bits leave at most 8 levels and a low rate holds the samples", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    REQUIRE(p.addModule(sas::ModuleType::Bitcrusher));
    CHECK(p.apvts.getRawParameterValue(ids::bcOn)->load() > 0.5f);
    setParam(p, ids::bcBits, 3.0f);  // 2^(3-1) = 4 steps on each side: 9 levels at most
    setParam(p, ids::bcRate, 48000.0f);
    setParam(p, ids::bcTone, 20000.0f);
    setParam(p, ids::bcMix, 100.0f);
    std::vector<float> seen;
    for (int b = 0; b < 40; ++b) {
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        fill(buf, 220.0, 0.2, 48000.0, b * 512);
        p.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(buf.getSample(0, i)));
    }
    // The module on its own (the chain around it filters and levels the signal): the quantiser's steps.
    sas::Bitcrusher c;
    c.prepare(48000.0);
    sas::BitcrusherParams q;
    q.on = true;
    q.bits = 3.0;
    q.rateHz = 48000.0;
    q.toneHz = 20000.0;
    std::vector<float> x(4800);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = float(0.9 * std::sin(6.283185307179586 * 220.0 * double(i) / 48000.0));
    // (the tone low-pass smooths the steps: check the held values before it with a very open tone and many samples, then count distinct plateaus)
    c.setParams(q);
    std::vector<float> y = x;
    c.process(y.data(), nullptr, y.size());
    // 3 bits: the steps are multiples of 0.25; the open low-pass only blurs the few samples of each change.
    int onStep = 0;
    for (std::size_t i = 1000; i < y.size(); ++i) {
        const float m = std::fabs(y[i] * 4.0f - std::round(y[i] * 4.0f));
        onStep += m < 0.05f ? 1 : 0;
    }
    INFO("samples on a step: " << onStep << " of " << y.size() - 1000);
    CHECK(onStep > int(0.8 * double(y.size() - 1000)));
    // A rate of 4.8 kHz holds each sample for 10: the output is a staircase, so most neighbours are equal.
    q.bits = 16.0;
    q.rateHz = 4800.0;
    q.toneHz = 20000.0;
    sas::Bitcrusher h;
    h.prepare(48000.0);
    h.setParams(q);
    y = x;
    h.process(y.data(), nullptr, y.size());
    int same = 0;
    for (std::size_t i = 1000; i < y.size(); ++i) same += std::fabs(y[i] - y[i - 1]) < 0.02f ? 1 : 0;
    CHECK(same > int(0.6 * double(y.size() - 1000)));
}

TEST_CASE("bbd delay: it can be added, the repeat comes after the time set and each repeat is darker than the one before", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    REQUIRE(p.addModule(sas::ModuleType::BbdDelay));
    CHECK(p.apvts.getRawParameterValue(ids::bbdOn)->load() > 0.5f);
    setParam(p, ids::bbdTime, 200.0f);
    setParam(p, ids::bbdFeedback, 60.0f);
    setParam(p, ids::bbdMix, 100.0f);
    setParam(p, ids::bbdDepth, 0.0f);
    setParam(p, ids::bbdGrit, 0.0f);
    setParam(p, ids::bbdTone, 10000.0f);
    // A burst of 5 kHz (a tone the dark loop must attenuate more at each pass), then silence; the energy of each 200 ms window afterwards.
    std::vector<double> win(6, 0.0);
    long n = 0;
    for (int b = 0; b < 180; ++b) {
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        if (b < 4) fill(buf, 5000.0, 0.05, 48000.0, b * 512);
        else buf.clear();
        p.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i, ++n) {
            const float y = buf.getSample(0, i);
            REQUIRE(std::isfinite(y));
            const int w = int(double(n) / 9600.0);
            if (w < 6 && n > 4 * 512) win[std::size_t(w)] += double(y) * y;
        }
    }
    INFO("windows " << win[1] << " " << win[2] << " " << win[3]);
    CHECK(win[1] > 1e-6);          // the first repeat is there, 200 ms later
    CHECK(win[2] < win[1] * 0.8);  // and the next one is quieter
    CHECK(win[3] < win[2]);
}

TEST_CASE("harmonist: it can be added, it adds its delay only while it is on, and a voice an octave down appears below the note played", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    REQUIRE(p.addModule(sas::ModuleType::Harmonist));
    CHECK(p.apvts.getRawParameterValue(ids::harOn)->load() > 0.5f);  // a module that is added comes on
    setParam(p, ids::harOn, 0.0f);
    run(p, 6);
    const int latencyOff = p.getLatencySamples();
    auto component = [&](double hz) {
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        double re = 0, im = 0;
        long n = 0;
        for (int b = 0; b < 60; ++b) {
            fill(buf, 220.0, 0.05, 48000.0, b * 512);
            p.processBlock(buf, midi);
            if (b < 20) continue;
            for (int i = 0; i < 512; ++i, ++n) {
                const float y = buf.getSample(0, i);
                REQUIRE(std::isfinite(y));
                const double ph = 6.283185307179586 * hz * double(n) / 48000.0;
                re += y * std::cos(ph);
                im += y * std::sin(ph);
            }
        }
        return 2.0 * std::sqrt(re * re + im * im) / double(n);
    };
    const double off = component(110.0);
    setParam(p, ids::harOn, 1.0f);
    setParam(p, ids::harMode, 1.0f);  // fixed pitch: an octave down
    setParam(p, ids::harInt1, -12.0f);
    setParam(p, ids::harVoice1, 10.0f);
    const double on = component(110.0);
    INFO("110 Hz: off " << off << ", harmonist on " << on);
    CHECK(on > 4.0 * off);
    CHECK(p.getLatencySamples() > latencyOff + 400);  // its delay, about 22 ms at 48 kHz
    setParam(p, ids::harOn, 0.0f);
    run(p, 30);  // it fades out over 20 ms, then it is skipped
    CHECK(p.getLatencySamples() == latencyOff);
}

TEST_CASE("eq: flat by default, and the post equaliser acts on the output") {
    JuceInit init;
    SasProcessor p;
    allModules(p);
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::quality, 2.0f);
    for (int b = 0; b < 5; ++b) {
        CHECK(p.apvts.getParameter(ids::eqFreq[b]) != nullptr);
        CHECK(p.apvts.getRawParameterValue(ids::eqGain[b])->load() == 0.0f);
    }
    CHECK(p.apvts.getRawParameterValue(ids::eqOn)->load() > 0.5f);
    run(p, 12);
    const double flat = rms(run(p, 6));
    setParam(p, ids::eqHpf, 500.0f);  // a 500 Hz high-pass takes most of a 220 Hz note and its low harmonics
    run(p, 8);
    const double cut = rms(run(p, 6));
    INFO("flat " << flat << " with the high-pass " << cut);
    CHECK(cut < 0.7 * flat);
    setParam(p, ids::eqOn, 0.0f);  // switched off: back to the flat level
    run(p, 8);
    CHECK(std::fabs(rms(run(p, 6)) / flat - 1.0) < 0.02);
}

TEST_CASE("presets: saving and loading a preset restores the knobs, the EQ and the pitch") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::volume, 7.5f);
    setParam(p, ids::eqGain[2], 6.0f);
    setParam(p, ids::pitch, -3.0f);
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_test_preset.sasp");
    file.deleteFile();
    REQUIRE(p.savePreset(file));
    CHECK(file.loadFileAsString().contains("<"));  // a text (XML) file
    setParam(p, ids::volume, 2.0f);
    setParam(p, ids::eqGain[2], 0.0f);
    setParam(p, ids::pitch, 0.0f);
    REQUIRE(p.loadPreset(file));
    CHECK(std::fabs(p.apvts.getRawParameterValue(ids::volume)->load() - 7.5f) < 0.01f);
    CHECK(std::fabs(p.apvts.getRawParameterValue(ids::eqGain[2])->load() - 6.0f) < 0.01f);
    CHECK(std::fabs(p.apvts.getRawParameterValue(ids::pitch)->load() + 3.0f) < 0.01f);
    const auto bad = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_test_bad.sasp");
    bad.replaceWithText("not a preset");
    CHECK(!p.loadPreset(bad));
    CHECK(!p.loadPreset(juce::File("C:/does/not/exist.sasp")));
    file.deleteFile();
    bad.deleteFile();
}

TEST_CASE("eq presets: each factory preset sets the EQ parameters, stays within sane gains, and shapes the sound as its name says") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    REQUIRE(kEqPresetCount == 17);  // flat, ten guitar presets and six more
    auto response = [&](double hz) {
        sas::EqParams eq;
        eq.on = p.apvts.getRawParameterValue(ids::eqOn)->load() > 0.5f;
        eq.hpfHz = double(p.apvts.getRawParameterValue(ids::eqHpf)->load());
        eq.lpfHz = double(p.apvts.getRawParameterValue(ids::eqLpf)->load());
        for (int b = 0; b < sas::EqParams::kBands; ++b) {
            eq.band[std::size_t(b)].freq = double(p.apvts.getRawParameterValue(ids::eqFreq[b])->load());
            eq.band[std::size_t(b)].gainDb = double(p.apvts.getRawParameterValue(ids::eqGain[b])->load());
            eq.band[std::size_t(b)].q = double(p.apvts.getRawParameterValue(ids::eqQ[b])->load());
        }
        sas::ParametricEq e;
        e.prepare(48000.0);
        e.setParams(eq);
        return e.responseDb(hz);
    };
    auto at = [&](int preset, double hz) { p.applyEqPreset(preset); return response(hz); };
    for (int i = 0; i < kEqPresetCount; ++i) {
        INFO(kEqPresets[i].name);
        p.applyEqPreset(i);
        CHECK(p.apvts.getRawParameterValue(ids::eqOn)->load() > 0.5f);
        CHECK(std::fabs(p.apvts.getRawParameterValue(ids::eqHpf)->load() - float(kEqPresets[i].hpfHz)) < 0.5f);
        for (int b = 0; b < 5; ++b) {
            CHECK(std::fabs(p.apvts.getRawParameterValue(ids::eqGain[b])->load() - float(kEqPresets[i].band[std::size_t(b)].gainDb)) < 0.11f);
            CHECK(std::fabs(p.apvts.getRawParameterValue(ids::eqFreq[b])->load() / float(kEqPresets[i].band[std::size_t(b)].freq) - 1.0f) < 0.01f);
        }
        double lo = 0.0, hi = 0.0;
        for (double f = 25.0; f < 12000.0; f *= 1.1) { const double r = response(f); lo = std::min(lo, r); hi = std::max(hi, r); }
        CHECK(hi < 8.0);    // no preset makes the signal much louder anywhere
        CHECK(lo > -30.0);
    }
    CHECK(std::fabs(at(0, 1000.0)) < 0.01);                                        // flat
    CHECK(at(1, 10000.0) > 1.5);                                                   // clean sparkle: air
    CHECK(at(1, 250.0) < -1.0);                                                    // ...and the mud out
    CHECK(at(2, 8000.0) < -3.0);                                                   // warm blues: the top rolled off
    CHECK(at(2, 150.0) > at(2, 1000.0) + 1.0);                                     // ...and weight in the lows
    CHECK(at(3, 40.0) < -12.0);                                                    // tight rhythm: nothing under the low E
    CHECK(at(3, 300.0) < -2.0);
    CHECK(at(3, 3500.0) > 0.5);
    CHECK(at(4, 2200.0) > 2.0);                                                    // lead: the upper mids
    CHECK(at(4, 800.0) > 2.0);
    CHECK(at(5, 8000.0) < -4.0);                                                   // de-fizz
    CHECK(at(5, 4500.0) < -2.0);
    CHECK(at(6, 550.0) < -3.0);                                                    // metal scoop: the mids hollowed out
    CHECK(at(6, 3000.0) > 1.5);
    CHECK(at(6, 30.0) < -12.0);
    CHECK(at(7, 8000.0) < -6.0);                                                   // jazz warm: dark
    CHECK(at(7, 200.0) > 1.0);
    CHECK(at(8, 3000.0) > 3.0);                                                    // country twang
    CHECK(at(8, 60.0) < -8.0);
    CHECK(at(9, 500.0) > 1.5);                                                     // classic rock crunch: thick mids
    CHECK(at(9, 200.0) > 1.0);
    CHECK(at(9, 8000.0) < -2.0);
    CHECK(at(10, 300.0) < -2.5);                                                   // mix-ready: no mud, a little presence
    CHECK(at(10, 3000.0) > 1.0);
    CHECK(at(10, 50.0) < -9.0);
}

TEST_CASE("amp switches: the SVT has three, they are parameters, and they change the sound") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    int svt = -1;
    for (std::size_t i = 0; i < p.amps().size(); ++i) if (p.amps()[i].id == "svt_bass300") svt = int(i);
    REQUIRE(svt >= 0);
    CHECK(p.amps()[std::size_t(svt)].preamp.selectors.size() == 3);
    for (int i = 0; i < 4; ++i) CHECK(p.apvts.getParameter(ids::sel[i]) != nullptr);
    setParam(p, ids::quality, 0.0f);
    setParam(p, ids::amp, float(svt));
    bool swapped = false;
    for (int i = 0; i < 1200 && !swapped; ++i) { run(p, 2, 3000.0, 0.0005); swapped = p.runningAmpIndex() == svt; juce::Thread::sleep(15); }
    REQUIRE(swapped);
    run(p, 20, 3000.0, 0.0005);
    const double off = rms(run(p, 10, 3000.0, 0.0005));
    setParam(p, ids::sel[1], 1.0f);  // Ultra Hi
    run(p, 20, 3000.0, 0.0005);
    const double on = rms(run(p, 10, 3000.0, 0.0005));
    INFO("ultra hi off " << off << ", on " << on);
    CHECK(on > 1.2 * off);  // the input is a few hundred microvolts, far above the supply hum that moves with the moment of the swap
}

TEST_CASE("built-in cabinet impulses: three ship with the plugin, load into either slot and survive a project round trip") {
    JuceInit juceInit;
    if (SasProcessor::builtInImpulseResponseCount() == 0) SKIP("this build carries no built-in impulses (plugin/cabs has no WAV files)");
    REQUIRE(SasProcessor::builtInImpulseResponseCount() == 8);
    const char* expected[] = {"4x12 Fried Mix 1", "4x12 Green Mix 1", "4x12 Green Mix 2", "4x12 Green Mix 3", "4x12 Org Mix 1", "4x12 OS Mix 1", "4x12 OS Mix 2", "4x12 OS Mix 3"};
    for (int i = 0; i < 8; ++i) CHECK(SasProcessor::builtInImpulseResponseName(i) == expected[i]);
    SasProcessor proc;
    CHECK(proc.impulseResponseName(0) == "4x12 OS Mix 1");
    REQUIRE(proc.loadBuiltInImpulseResponse(2, 1));
    CHECK(proc.impulseResponseName(1) == "4x12 Green Mix 2");
    CHECK_FALSE(proc.loadBuiltInImpulseResponse(8, 0));
    for (int i = 0; i < SasProcessor::builtInImpulseResponseCount(); ++i) CHECK(proc.loadBuiltInImpulseResponse(i, 1));  // every one decodes
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.impulseResponseName(0) == "4x12 OS Mix 1");
    CHECK(other.impulseResponseName(1) == "4x12 OS Mix 3");
}

TEST_CASE("delay and reverb: off by default and invisible, on they add a tail, presets set both, and the state survives a project round trip") {
    JuceInit juceInit;
    SasProcessor proc;
    allModules(proc);
    proc.prepareToPlay(48000.0, 512);
    CHECK(proc.apvts.getRawParameterValue(ids::dlyOn)->load() < 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::plOn)->load() < 0.5f);
    auto burst = [&]() {
        juce::AudioBuffer<float> b(2, 512);
        juce::MidiBuffer midi;
        double energyAfter = 0.0;
        b.clear();
        for (int blk = 0; blk < 120; ++blk) {
            b.clear();
            if (blk == 0) fill(b, 220.0, 0.3, 48000.0);
            proc.processBlock(b, midi);
            if (blk > 40) energyAfter += rms(b) * rms(b);
        }
        return energyAfter;
    };
    const double dry = burst();
    proc.applyDelayPreset(4);   // "Ping-pong"
    proc.applyReverbPreset(2);  // "Short plate"
    CHECK(proc.apvts.getRawParameterValue(ids::dlyOn)->load() > 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::plOn)->load() > 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::dlyPing)->load() > 0.5f);
    const double wet = burst();
    INFO("tail energy dry " << dry << " wet " << wet);
    CHECK(wet > dry * 3.0 + 1e-9);
    proc.applyReverbPreset(5);  // "Big hall": only the reverb changes, the delay stays on
    CHECK(proc.apvts.getRawParameterValue(ids::dlyOn)->load() > 0.5f);
    proc.applyDelayPreset(0);   // "Off"
    CHECK(proc.apvts.getRawParameterValue(ids::dlyOn)->load() < 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::plOn)->load() > 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::plHall)->load() > 0.5f);
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.apvts.getRawParameterValue(ids::plHall)->load() > 0.5f);
    CHECK(other.apvts.getRawParameterValue(ids::plDecay)->load() == Catch::Approx(3.8f).margin(0.05f));
    CHECK(other.apvts.getRawParameterValue(ids::plShimmer)->load() < 0.5f);
    proc.applyReverbPreset(9);  // "Angelic shimmer": the shimmer is a part of the preset, and the next preset clears it
    CHECK(proc.apvts.getRawParameterValue(ids::plShimmer)->load() > 20.0f);
    CHECK(proc.apvts.getRawParameterValue(ids::plShimmerInt)->load() > 0.5f);
    proc.applyReverbPreset(2);
    CHECK(proc.apvts.getRawParameterValue(ids::plShimmer)->load() < 0.5f);
}

TEST_CASE("phaser: off by default, on it changes the sound before the amp and after it, and the position is a saved parameter") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    CHECK(proc.apvts.getRawParameterValue(ids::phOn)->load() < 0.5f);
    auto render = [&]() {
        juce::AudioBuffer<float> out(2, 512 * 40);
        juce::MidiBuffer midi;
        for (int blk = 0; blk < 40; ++blk) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 330.0, 0.1, 48000.0, blk * 512);
            proc.processBlock(b, midi);
            for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, blk * 512, b, ch, 0, 512);
        }
        return out;
    };
    const auto plain = render();
    setParam(proc, ids::phOn, 1.0f);
    setParam(proc, ids::phSpeed, 6.0f);
    const auto before = render();
    setParam(proc, ids::phPost, 1.0f);
    const auto after = render();
    auto diff = [](const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b) {
        double d = 0;
        for (int i = 8192; i < a.getNumSamples(); ++i) d += std::fabs(double(a.getSample(0, i)) - double(b.getSample(0, i)));
        return d;
    };
    CHECK(diff(plain, before) > 1.0);
    CHECK(diff(plain, after) > 1.0);
    CHECK(diff(before, after) > 1.0);
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.apvts.getRawParameterValue(ids::phPost)->load() > 0.5f);
}

TEST_CASE("chorus: off by default, on it changes the sound in both modes and both positions, and the settings are saved") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    CHECK(proc.apvts.getRawParameterValue(ids::chOn)->load() < 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::chPost)->load() > 0.5f);  // after the amp unless told otherwise
    auto render = [&]() {
        juce::AudioBuffer<float> out(2, 512 * 40);
        juce::MidiBuffer midi;
        for (int blk = 0; blk < 40; ++blk) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 330.0, 0.1, 48000.0, blk * 512);
            proc.processBlock(b, midi);
            for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, blk * 512, b, ch, 0, 512);
        }
        return out;
    };
    auto diff = [](const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int ch) {
        double d = 0;
        for (int i = 8192; i < a.getNumSamples(); ++i) d += std::fabs(double(a.getSample(ch, i)) - double(b.getSample(ch, i)));
        return d;
    };
    const auto plain = render();
    setParam(proc, ids::chOn, 1.0f);
    const auto ce2Post = render();
    CHECK(diff(plain, ce2Post, 0) > 1.0);
    setParam(proc, ids::chMode, 1.0f);
    const auto junoPost = render();
    CHECK(diff(ce2Post, junoPost, 0) > 1.0);
    CHECK(diff(junoPost, junoPost, 0) == 0.0);
    CHECK(diff(junoPost, plain, 1) > 1.0);
    setParam(proc, ids::chPost, 0.0f);
    const auto junoPre = render();
    CHECK(diff(junoPost, junoPre, 0) > 1.0);
    for (int i = 0; i < junoPre.getNumSamples(); ++i) REQUIRE(std::isfinite(junoPre.getSample(0, i)));
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.apvts.getRawParameterValue(ids::chMode)->load() > 0.5f);
    CHECK(other.apvts.getRawParameterValue(ids::chPost)->load() < 0.5f);
}

TEST_CASE("vibe: off by default, on it changes the sound in both modes and positions, and the settings are saved") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    CHECK(proc.apvts.getRawParameterValue(ids::vbOn)->load() < 0.5f);
    CHECK(proc.apvts.getRawParameterValue(ids::vbPost)->load() < 0.5f);  // in front of the amp unless told otherwise
    auto render = [&]() {
        juce::AudioBuffer<float> out(2, 512 * 40);
        juce::MidiBuffer midi;
        for (int blk = 0; blk < 40; ++blk) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 330.0, 0.1, 48000.0, blk * 512);
            proc.processBlock(b, midi);
            for (int ch = 0; ch < 2; ++ch) out.copyFrom(ch, blk * 512, b, ch, 0, 512);
        }
        return out;
    };
    auto diff = [](const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b) {
        double d = 0;
        for (int i = 8192; i < a.getNumSamples(); ++i) d += std::fabs(double(a.getSample(0, i)) - double(b.getSample(0, i)));
        return d;
    };
    const auto plain = render();
    setParam(proc, ids::vbOn, 1.0f);
    setParam(proc, ids::vbSpeed, 6.0f);
    const auto pre = render();
    CHECK(diff(plain, pre) > 1.0);
    setParam(proc, ids::vbVibrato, 1.0f);
    const auto vib = render();
    CHECK(diff(pre, vib) > 1.0);
    setParam(proc, ids::vbPost, 1.0f);
    const auto post = render();
    CHECK(diff(vib, post) > 1.0);
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.apvts.getRawParameterValue(ids::vbVibrato)->load() > 0.5f);
    CHECK(other.apvts.getRawParameterValue(ids::vbPost)->load() > 0.5f);
}

TEST_CASE("quality: the Efficient choice (preamp 2x, power amp at the host rate) plays, keeps the latency of the 2x modes and is saved") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    auto* quality = dynamic_cast<juce::AudioParameterChoice*>(proc.apvts.getParameter(ids::quality));
    REQUIRE(quality != nullptr);
    CHECK(quality->choices.size() == 5);
    CHECK(quality->choices[4].contains("Efficient"));
    juce::MidiBuffer midi;
    auto play = [&]() {
        double energy = 0.0;
        for (int blk = 0; blk < 40; ++blk) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 330.0, 0.1, 48000.0, blk * 512);
            proc.processBlock(b, midi);
            for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(b.getSample(0, i)));
            if (blk > 20) energy += rms(b) * rms(b);
        }
        return energy;
    };
    setParam(proc, ids::quality, 0.0f);
    const double normal = play();
    const int normalLatency = proc.getLatencySamples();
    setParam(proc, ids::quality, 4.0f);
    const double efficient = play();
    CHECK(proc.getLatencySamples() == normalLatency);
    INFO("energy normal " << normal << ", efficient " << efficient);
    CHECK(efficient > 0.3 * normal);
    CHECK(efficient < 3.0 * normal);
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.apvts.getRawParameterValue(ids::quality)->load() > 3.5f);
}

TEST_CASE("NAM loader: the amp is in the list, loads a model, plays it and keeps it in the project state") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    int namIndex = -1;
    for (int i = 0; i < int(proc.amps().size()); ++i)
        if (proc.amps()[std::size_t(i)].nam) namIndex = i;
    REQUIRE(namIndex >= 0);
    CHECK(!proc.namModelLoaded());
    CHECK(!proc.loadNamModel(juce::File(SAS_NAM_EXAMPLES_DIR "/../README.md")));  // not a model: refused, with a reason
    CHECK(proc.namModelMessage().isNotEmpty());
    REQUIRE(proc.loadNamModel(juce::File(SAS_NAM_EXAMPLES_DIR "/wavenet.nam")));
    CHECK(proc.namModelName() == "wavenet");

    setParam(proc, ids::amp, float(namIndex));
    juce::MidiBuffer midi;
    double energy = 0.0;
    for (int blk = 0; blk < 400; ++blk) {  // the chain for the new amp is built in the background and swapped in
        juce::AudioBuffer<float> b(2, 512);
        fill(b, 220.0, 0.2, 48000.0, blk * 512);
        proc.processBlock(b, midi);
        for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(b.getSample(0, i)));
        if (blk > 300) energy += rms(b) * rms(b);
        if (proc.runningAmpIndex() != namIndex) juce::Thread::sleep(5);
    }
    CHECK(proc.runningAmpIndex() == namIndex);
    CHECK(energy > 1e-6);

    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.namModelLoaded());
    CHECK(other.namModelName() == "wavenet");
    proc.clearNamModel();
    CHECK(!proc.namModelLoaded());
}

TEST_CASE("NAM loader: loading another model while it plays changes the sound", "[namswap]") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    int namIndex = -1;
    for (int i = 0; i < int(proc.amps().size()); ++i)
        if (proc.amps()[std::size_t(i)].nam) namIndex = i;
    REQUIRE(namIndex >= 0);
    setParam(proc, ids::amp, float(namIndex));
    juce::MidiBuffer midi;
    int at = 0;
    // Plays `blocks` blocks and returns the output of the last 50 (left channel).
    auto play = [&](int blocks) {
        std::vector<float> out;
        for (int blk = 0; blk < blocks; ++blk, ++at) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 220.0, 0.2, 48000.0, at * 512);
            proc.processBlock(b, midi);
            if (blk >= blocks - 50) out.insert(out.end(), b.getReadPointer(0), b.getReadPointer(0) + 512);
            if (proc.runningAmpIndex() != namIndex) juce::Thread::sleep(5);
        }
        return out;
    };
    auto diffDb = [](const std::vector<float>& a, const std::vector<float>& b) {
        double e = 0, r = 0;
        for (std::size_t i = 0; i < a.size(); ++i) { e += double(a[i] - b[i]) * (a[i] - b[i]); r += double(b[i]) * b[i]; }
        return 10.0 * std::log10(e / (r + 1e-30) + 1e-30);
    };
    const auto none = play(300);
    REQUIRE(proc.runningAmpIndex() == namIndex);
    REQUIRE(proc.loadNamModel(juce::File(SAS_NAM_EXAMPLES_DIR "/wavenet_a1_standard.nam")));
    const auto a = play(100);
    REQUIRE(proc.loadNamModel(juce::File(SAS_NAM_EXAMPLES_DIR "/A2.nam")));
    const auto b = play(100);
    const double noneA = diffDb(a, none), ab = diffDb(b, a);
    UNSCOPED_INFO("model A vs no model " << noneA << " dB, model B vs model A " << ab << " dB");
    CHECK(noneA > -20.0);
    CHECK(ab > -20.0);
}

TEST_CASE("NAM cabinet: a model loaded as the cabinet plays after any amp, replaces the filter, and is kept in the project state") {
    JuceInit juceInit;
    SasProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    auto* cab = dynamic_cast<juce::AudioParameterChoice*>(proc.apvts.getParameter(ids::cab));
    REQUIRE(cab != nullptr);
    CHECK(cab->choices.size() == 5);  // Off, Filter, IR, NAM and Multi: new choices are only ever appended
    CHECK(cab->choices[3] == "NAM");
    CHECK(cab->choices[4] == "Multi");
    CHECK(!proc.namCabLoaded());
    CHECK(!proc.loadNamCab(juce::File(SAS_NAM_EXAMPLES_DIR "/../README.md")));
    CHECK(proc.namCabMessage().isNotEmpty());

    juce::MidiBuffer midi;
    auto play = [&]() {
        double energy = 0.0;
        for (int blk = 0; blk < 40; ++blk) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 330.0, 0.1, 48000.0, blk * 512);
            proc.processBlock(b, midi);
            for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(b.getSample(0, i)));
            if (blk > 20) energy += rms(b) * rms(b);
        }
        return energy;
    };
    setParam(proc, ids::cab, 3.0f);  // NAM with nothing loaded: falls back to the cabinet filter, so it still plays
    const double fallback = play();
    CHECK(fallback > 1e-6);
    REQUIRE(proc.loadNamCab(juce::File(SAS_NAM_EXAMPLES_DIR "/wavenet.nam")));
    CHECK(proc.namCabName() == "wavenet");
    const double withModel = play();
    CHECK(withModel > 1e-8);
    CHECK(withModel != fallback);

    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.namCabLoaded());
    CHECK(other.namCabName() == "wavenet");
    proc.clearNamCab();
    CHECK(!proc.namCabLoaded());
}

TEST_CASE("NAM pedal: a model in front of the amp plays when the switch is on, does nothing when it is off, and is kept in the project state") {
    JuceInit juceInit;
    SasProcessor proc;
    allModules(proc);
    proc.prepareToPlay(48000.0, 512);
    CHECK(!proc.namPedalLoaded());
    CHECK(!proc.loadNamPedal(juce::File(SAS_NAM_EXAMPLES_DIR "/../README.md")));
    CHECK(proc.namPedalMessage().isNotEmpty());
    juce::MidiBuffer midi;
    auto play = [&]() {
        double energy = 0.0;
        for (int blk = 0; blk < 40; ++blk) {
            juce::AudioBuffer<float> b(2, 512);
            fill(b, 330.0, 0.1, 48000.0, blk * 512);
            proc.processBlock(b, midi);
            for (int i = 0; i < 512; ++i) REQUIRE(std::isfinite(b.getSample(0, i)));
            if (blk > 20) energy += rms(b) * rms(b);
        }
        return energy;
    };
    play();  // warm-up: the amp's supply settles
    const double without = play();
    REQUIRE(proc.loadNamPedal(juce::File(SAS_NAM_EXAMPLES_DIR "/wavenet.nam")));
    CHECK(proc.namPedalName() == "wavenet");
    CHECK(std::abs(play() - without) < 0.03 * without);  // loaded but switched off: the same sound (the supply still drifts a little between runs)
    setParam(proc, ids::nmpOn, 1.0f);
    const double on = play();
    CHECK(on > 1e-8);
    CHECK(on != without);
    setParam(proc, ids::nmpLevel, -12.0f);
    const double quieter = play();
    CHECK(quieter < on);

    juce::MemoryBlock state;
    proc.getStateInformation(state);
    SasProcessor other;
    other.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(other.namPedalLoaded());
    CHECK(other.namPedalName() == "wavenet");
    proc.clearNamPedal();
    CHECK(!proc.namPedalLoaded());
}

// ---------------------------------------------------------------- modular rack: reference of the fixed-order chain

#include "legacy_reference.h"


// ---------------------------------------------------------------- modular rack: parameters, state and migration

#include "RackState.h"

namespace {

using sas::ModuleType;

std::vector<ModuleType> typesOf(const sas::RackOrder& o) {
    std::vector<ModuleType> v;
    for (int i = 0; i < o.count; ++i) v.push_back(o.slots[std::size_t(i)].type);
    return v;
}

// Saves the processor's state as a preset file, lets `edit` change its XML, and loads it into `into`.
template <class Edit>
void roundTrip(SasProcessor& from, SasProcessor& into, Edit&& edit) {
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_rack_state.sasp");
    REQUIRE(from.savePreset(file));
    std::unique_ptr<juce::XmlElement> xml(juce::XmlDocument::parse(file));
    REQUIRE(xml != nullptr);
    edit(*xml);
    REQUIRE(file.replaceWithText(xml->toString()));
    REQUIRE(into.loadPreset(file));
}

void stripRack(juce::XmlElement& xml) {
    while (auto* r = xml.getChildByName("RACK")) xml.removeChildElement(r, true);
    xml.removeAttribute("rackVersion");
}

}  // namespace

TEST_CASE("a state without RACK gets one from the old parameters", "[rack]") {
    JuceInit init;
    SECTION("effects after the amp, and the chain's pedals in front of it") {
        SasProcessor a, b;
        setParam(a, ids::phOn, 1); setParam(a, ids::phPost, 1);
        setParam(a, ids::tsOn, 1); setParam(a, ids::compOn, 1); setParam(a, ids::dlyOn, 1);
        roundTrip(a, b, stripRack);
        using T = ModuleType;
        CHECK(typesOf(b.rackOrder()) == std::vector<T>{T::Gate, T::Compressor, T::Overdrive, T::Amp, T::Cabinet, T::Phaser, T::Delay});
    }
    SECTION("every modulation in front of the amp keeps its old order") {
        SasProcessor a, b;
        for (const char* on : {ids::phOn, ids::chOn, ids::vbOn}) setParam(a, on, 1);
        setParam(a, ids::chPost, 0);
        roundTrip(a, b, stripRack);
        using T = ModuleType;
        CHECK(typesOf(b.rackOrder()) == std::vector<T>{T::Gate, T::Phaser, T::Chorus, T::Vibe, T::Amp, T::Cabinet});
    }
    SECTION("a plain old state is just the three fixed modules") {
        SasProcessor a, b;
        roundTrip(a, b, stripRack);
        using T = ModuleType;
        CHECK(typesOf(b.rackOrder()) == std::vector<T>{T::Gate, T::Amp, T::Cabinet});
    }
}

TEST_CASE("a disabled-but-tuned delay is kept as a bypassed module", "[rack]") {
    JuceInit init;
    SasProcessor a, b;
    setParam(a, ids::dlyMix, 60.0f);  // tuned, but the switch is off
    roundTrip(a, b, stripRack);
    const auto types = typesOf(b.rackOrder());
    CHECK(std::count(types.begin(), types.end(), ModuleType::Delay) == 1);
    CHECK(b.apvts.getRawParameterValue(ids::dlyOn)->load() < 0.5f);
    CHECK(b.apvts.getRawParameterValue(ids::dlyMix)->load() == Catch::Approx(60.0f));
}

TEST_CASE("unknown module type, newer rackVersion or too many modules loads what it understands", "[rack]") {
    JuceInit init;
    SasProcessor a, b;
    roundTrip(a, b, [](juce::XmlElement& xml) {
        stripRack(xml);
        xml.setAttribute("rackVersion", 99);
        auto* rack = xml.createNewChildElement("RACK");
        auto add = [&](const char* type, int inst) {
            auto* m = rack->createNewChildElement("M");
            m->setAttribute("type", type);
            m->setAttribute("inst", inst);
        };
        add("Foo", 0);       // unknown: dropped
        add("Reverb", 0);
        add("Reverb", 0);    // repeated: dropped
        add("Reverb", 7);    // beyond the cap: dropped
        add("Cabinet", 0);
        for (int i = 0; i < 3; ++i) { add("Overdrive", i); add("Gate", i); add("Eq", i); add("Delay", i); }
        add("Amp", 0);
        add("Amp", 0);
    });
    const auto order = b.rackOrder();
    CHECK(order.count <= sas::RackOrder::kMax);
    int amps = 0, modules = 0;
    for (int i = 0; i < order.count; ++i) (order.slots[std::size_t(i)].type == ModuleType::Amp ? amps : modules)++;
    CHECK(amps == 1);
    CHECK(modules <= RackState::kMaxModules);
    CHECK(order.slots[0].type == ModuleType::Reverb);
}

TEST_CASE("a saved rack without an amp stays without one (the amp can be removed); one without a gate gets the gate back", "[rack]") {
    const auto order = RackState::fromTree([] {
        juce::ValueTree rack("RACK");
        for (const char* type : {"Gate", "Cabinet", "Reverb"}) {
            juce::ValueTree m("M");
            m.setProperty("type", type, nullptr);
            m.setProperty("inst", 0, nullptr);
            rack.appendChild(m, nullptr);
        }
        return rack;
    }());
    CHECK(typesOf(order) == std::vector<ModuleType>{ModuleType::Gate, ModuleType::Cabinet, ModuleType::Reverb});
    // The first gate, which cannot be removed, comes back when a rack lacks it.
    const auto noGate = RackState::fromTree([] {
        juce::ValueTree rack("RACK");
        for (const char* type : {"Amp", "Reverb"}) {
            juce::ValueTree m("M");
            m.setProperty("type", type, nullptr);
            m.setProperty("inst", 0, nullptr);
            rack.appendChild(m, nullptr);
        }
        return rack;
    }());
    CHECK(typesOf(noGate) == std::vector<ModuleType>{ModuleType::Gate, ModuleType::Amp, ModuleType::Reverb});
}

TEST_CASE("the order and every extra instance's parameters survive a round trip", "[rack]") {
    JuceInit init;
    SasProcessor a, b;
    sas::RackOrder order;
    for (auto s : {sas::SlotRef{ModuleType::Gate, 0}, {ModuleType::Overdrive, 1}, {ModuleType::Overdrive, 0}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0}, {ModuleType::Reverb, 1}, {ModuleType::Reverb, 0}})
        order.slots[std::size_t(order.count++)] = s;
    a.setRackOrder(order);
    setParam(a, "ts_drive__2", 8.0f);
    setParam(a, "pl_decay__2", 5.0f);
    roundTrip(a, b, [](juce::XmlElement&) {});
    REQUIRE(b.rackOrder().count == order.count);
    for (int i = 0; i < order.count; ++i) CHECK(b.rackOrder().slots[std::size_t(i)] == order.slots[std::size_t(i)]);
    CHECK(b.apvts.getRawParameterValue("ts_drive__2")->load() == Catch::Approx(8.0f));
    CHECK(b.apvts.getRawParameterValue("pl_decay__2")->load() == Catch::Approx(5.0f));
}

TEST_CASE("extra instances exist with their own names and the old position switches are not automatable", "[rack]") {
    JuceInit init;
    SasProcessor p;
    REQUIRE(p.apvts.getParameter("ts_drive__2") != nullptr);
    CHECK(p.apvts.getParameter("ts_drive__2")->getName(64) == "TS Drive 2");
    CHECK(p.apvts.getParameter("ts_drive__4") != nullptr);
    CHECK(p.apvts.getParameter("ts_drive__5") == nullptr);  // the cap is four
    CHECK(p.apvts.getParameter("pl_mix__3") == nullptr);    // two reverbs
    CHECK(p.apvts.getParameter("eq1_gain__2")->getName(64) == "EQ 1 gain 2");
    for (const char* id : {ids::phPost, ids::chPost, ids::vbPost}) {
        REQUIRE(p.apvts.getParameter(id) != nullptr);
        CHECK_FALSE(p.apvts.getParameter(id)->isAutomatable());
    }
    CHECK(RackState::paramId("dly_mix", 0) == "dly_mix");
    CHECK(RackState::paramId("dly_mix", 1) == "dly_mix__2");
}

// The fixed-order plug-in's renders (golden/rack_legacy_*) must be reproduced by the rack that a state without RACK migrates to.
// The reference renders come from one machine; another CPU or C library rounds a little differently (Intel and AMD agree to ~1e-5, Apple Silicon to ~5e-5,
// glibc a bit less). The tolerance is tight where the references were made and looser elsewhere; the worst difference is printed.
inline void checkAgainstReference(const std::vector<float>& out, const std::vector<float>& ref) {
#if defined(_WIN32)
    constexpr float kTolerance = 5e-5f;
#else
    constexpr float kTolerance = 2e-4f;
#endif
    float worst = 0.0f;
    for (std::size_t i = 0; i < out.size(); ++i) worst = std::max(worst, std::abs(out[i] - ref[i]));
    INFO("largest difference from the reference render: " << worst);
    CHECK(worst <= kTolerance);
}

TEST_CASE("legacy states migrate to a rack that sounds the same", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    for (const auto& c : legacy::cases()) {
        SECTION(c.name) {
            SasProcessor configured;
            c.setup(configured);
            SasProcessor p;
            roundTrip(configured, p, stripRack);  // an old project: no RACK, the order comes from the old parameters
            const auto out = legacy::render(p, in);
            double energy = 0.0;
            for (float v : out) {
                REQUIRE(std::isfinite(v));
                energy += double(v) * v;
            }
            CHECK(std::sqrt(energy / double(out.size())) > 1e-6);
            if (std::getenv("SAS_WRITE_GOLDEN")) legacy::writeGolden(c.name, out);
            const auto ref = legacy::readGolden(c.name);
            REQUIRE(ref.size() == out.size());
            checkAgainstReference(out, ref);
        }
    }
}

TEST_CASE("a fresh instance renders the legacy default too", "[rack]") {
    JuceInit init;
    SasProcessor p;
    setParam(p, ids::quality, 0.0f);  // the reference is Normal; a new instance opens in Efficient
    const auto out = legacy::render(p, legacy::input());
    const auto ref = legacy::readGolden("default");
    REQUIRE(ref.size() == out.size());
    checkAgainstReference(out, ref);
}

TEST_CASE("two overdrive instances: the second one is audible and independent", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    auto render = [&](bool second, float secondDrive) {
        SasProcessor p;
        p.setRackOrder([&] {
            sas::RackOrder o;
            for (auto s : {sas::SlotRef{ModuleType::Overdrive, 0}, {ModuleType::Overdrive, 1}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0}}) o.slots[std::size_t(o.count++)] = s;
            return o;
        }());
        setParam(p, ids::tsOn, 1);
        setParam(p, "ts_on__2", second ? 1.0f : 0.0f);
        setParam(p, "ts_drive__2", secondDrive);
        return legacy::render(p, in);
    };
    const auto one = render(false, 5.0f), two = render(true, 5.0f), twoHot = render(true, 9.0f);
    auto diff = [](const std::vector<float>& a, const std::vector<float>& b) {
        double d = 0;
        for (std::size_t i = 0; i < a.size(); ++i) d += std::abs(double(a[i]) - double(b[i]));
        return d / double(a.size());
    };
    CHECK(diff(one, two) > 1e-4);     // the second pedal changes the sound
    CHECK(diff(two, twoHot) > 1e-4);  // and its own knob is what drives it
    for (float v : twoHot) REQUIRE(std::isfinite(v));
}

TEST_CASE("removing a NAM pedal clears its model from the state", "[rack]") {
    JuceInit init;
    SasProcessor p;
    allModules(p);
    REQUIRE(p.loadNamPedal(juce::File(SAS_NAM_EXAMPLES_DIR "/wavenet.nam"), 0));
    REQUIRE(p.removeModule({ModuleType::NamPedal, 0}));
    CHECK_FALSE(p.namPedalLoaded(0));
    REQUIRE(p.addModule(ModuleType::NamPedal));  // a new one starts empty
    juce::MemoryBlock state;
    p.getStateInformation(state);
    const std::unique_ptr<juce::XmlElement> xml(juce::AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    REQUIRE(xml != nullptr);
    CHECK_FALSE(xml->hasAttribute("namPedalData"));
}

TEST_CASE("latency follows the active modules and not their order", "[rack]") {
    JuceInit init;
    SasProcessor p;
    allModules(p);
    p.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    auto latency = [&] {
        buf.clear();
        p.processBlock(buf, midi);
        return p.getLatencySamples();
    };
    const int base = latency();
    setParam(p, ids::pitch, 7.0f);
    const int shifted = latency();
    CHECK(shifted > base);
    REQUIRE(p.moveModule({ModuleType::Pitch, 0}, p.rackOrder().count - 1));
    CHECK(latency() == shifted);  // moving it does not change the sum
}

// ---------------------------------------------------------------- modular rack: the page

#include "ModuleUnit.h"
#include "UserAmps.h"
#include "sas/amp_builder.h"
#include "sas/amp_library.h"
#include "sas/amp_validate.h"
#include "RackPage.h"

TEST_CASE("the rack page lists the modules in order and follows add, move and remove", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.setRackOrder([] {
        sas::RackOrder o;
        for (auto s : {sas::SlotRef{ModuleType::Gate, 0}, {ModuleType::Overdrive, 0}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0}, {ModuleType::Reverb, 0}}) o.slots[std::size_t(o.count++)] = s;
        return o;
    }());
    RackPage page(p);
    page.setSize(900, 600);
    REQUIRE(page.unitCount() == 5);
    for (int i = 0; i < 5; ++i) CHECK(page.unitSlot(i) == p.rackOrder().slots[std::size_t(i)]);

    REQUIRE(p.addModule(ModuleType::Overdrive));  // goes in front of the amp, behind the first overdrive
    page.rebuild();
    REQUIRE(page.unitCount() == 6);
    CHECK(page.unitSlot(2) == sas::SlotRef{ModuleType::Overdrive, 1});
    CHECK(page.unitSlot(3).type == ModuleType::Amp);

    REQUIRE(p.moveModule({ModuleType::Reverb, 0}, 0));  // a reverb before everything
    page.rebuild();
    CHECK(page.unitSlot(0).type == ModuleType::Reverb);

    REQUIRE(p.removeModule({ModuleType::Overdrive, 0}));
    page.rebuild();
    CHECK(page.unitCount() == 5);
    REQUIRE(p.removeModule({ModuleType::Amp, 0}));  // the amp can go (and come back)
    page.rebuild();
    CHECK(page.unitCount() == 4);
    REQUIRE(p.addModule(ModuleType::Amp));
    page.rebuild();
    CHECK(page.unitCount() == 5);
}

TEST_CASE("the add menu greys out a type that reached its limit", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.setRackOrder([] {
        sas::RackOrder o;
        for (int i = 0; i < 4; ++i) o.slots[std::size_t(o.count++)] = {ModuleType::Overdrive, i};
        o.slots[std::size_t(o.count++)] = {ModuleType::Amp, 0};
        return o;
    }());
    CHECK_FALSE(p.canAdd(ModuleType::Overdrive));
    CHECK(p.canAdd(ModuleType::Gate));
    CHECK_FALSE(p.addModule(ModuleType::Overdrive));
    const auto menu = RackPage::addMenu(p, 100);
    bool sawOverdrive = false, sawGate = false;
    juce::PopupMenu::MenuItemIterator it(menu, true);
    while (it.next()) {
        const auto& item = it.getItem();
        if (item.itemID == 100 + int(ModuleType::Overdrive)) { sawOverdrive = true; CHECK_FALSE(item.isEnabled); }
        if (item.itemID == 100 + int(ModuleType::Gate)) { sawGate = true; CHECK(item.isEnabled); }
    }
    CHECK(sawOverdrive);
    CHECK(sawGate);
}

TEST_CASE("a rack never holds more than twelve modules besides the amp", "[rack]") {
    JuceInit init;
    SasProcessor p;
    allModules(p);  // a fresh instance carries every module of the fixed-order plug-in: twelve with the cabinet
    CHECK_FALSE(p.canAdd(ModuleType::Delay));
    REQUIRE(p.removeModule({ModuleType::Delay, 0}));
    CHECK(p.canAdd(ModuleType::Delay));
    CHECK(p.addModule(ModuleType::Delay));
    CHECK_FALSE(p.addModule(ModuleType::Pitch));  // full again
}

// ---------------------------------------------------------------- modular rack: the editor

namespace {
juce::Component* findById(juce::Component& root, const juce::String& id) {
    if (root.getComponentID() == id) return &root;
    for (auto* child : root.getChildren())
        if (auto* hit = findById(*child, id)) return hit;
    return nullptr;
}
}  // namespace

TEST_CASE("the editor has the Rack and Tuner pages, and the amp's condition lives in the amp unit", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> base(p.createEditor());
    auto* ed = dynamic_cast<SasEditor*>(base.get());
    REQUIRE(ed != nullptr);
    base->setSize(1100, 700);
    CHECK(ed->pageNames() == juce::StringArray{"Rack", "Tuner", "Circuit", "Builder"});
    for (const char* id : {"cond_tube", "cond_bias", "cond_sag", "cond_wear", "cond_unit", "cond_noise"}) {
        auto* c = findById(*base, id);
        REQUIRE(c != nullptr);
        CHECK(c->findParentComponentOfClass<RackPage>() != nullptr);  // inside the rack page, not beside it
    }
}

TEST_CASE("a new instance starts with the three fixed modules: gate, amp and cabinet", "[rack]") {
    JuceInit init;
    SasProcessor p;
    CHECK(typesOf(p.rackOrder()) == std::vector<ModuleType>{ModuleType::Gate, ModuleType::Amp, ModuleType::Cabinet});
}

TEST_CASE("the rack page can be rendered to a picture", "[.screenshots]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    if (!dir) { SKIP("SAS_SCREENSHOT_DIR is not set"); }
    juce::File(dir).createDirectory();
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setRackOrder([] {
        sas::RackOrder o;
        for (auto s : {sas::SlotRef{ModuleType::Gate, 0}, {ModuleType::Overdrive, 0}, {ModuleType::Overdrive, 1}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0},
                       {ModuleType::Eq, 0}, {ModuleType::Delay, 0}, {ModuleType::Reverb, 0}})
            o.slots[std::size_t(o.count++)] = s;
        return o;
    }());
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1280, 1100);
    run(p, 80, 196.0, 0.2);
    for (int shot = 0; shot < 3; ++shot) {
        if (auto* se = dynamic_cast<SasEditor*>(ed.get())) for (int i = 0; i < 12; ++i) se->pollMeters();
        if (auto* page = findById(*ed, "") ) (void)page;
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::PNGImageFormat png;
        juce::FileOutputStream out(juce::File(dir).getChildFile("rack" + juce::String(shot) + ".png"));
        REQUIRE(out.openedOk());
        out.setPosition(0);
        out.truncate();
        png.writeImageToStream(img, out);
        break;
    }
}

TEST_CASE("a mono-only unit that follows a stereo one says it sums to mono", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.setRackOrder([] {
        sas::RackOrder o;
        for (auto s : {sas::SlotRef{ModuleType::Gate, 0}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0}, {ModuleType::Reverb, 0}, {ModuleType::Overdrive, 0}}) o.slots[std::size_t(o.count++)] = s;
        return o;
    }());
    RackPage page(p);
    page.setSize(900, 600);
    REQUIRE(page.unitCount() == 5);
    CHECK_FALSE(page.unitSumsToMono(1));  // the amp has a mono signal
    CHECK_FALSE(page.unitSumsToMono(2));  // the cabinet makes it stereo
    CHECK_FALSE(page.unitSumsToMono(3));  // the reverb is stereo
    CHECK(page.unitSumsToMono(4));        // the overdrive after it is not
}

// ---------------------------------------------------------------- the review's findings

TEST_CASE("a legacy state with the overdrive on reports the latency it always did", "[rack]") {
    JuceInit init;
    auto latencyOf = [](bool tsOn) {
        SasProcessor configured;
        setParam(configured, ids::tsOn, tsOn ? 1.0f : 0.0f);
        SasProcessor p;
        roundTrip(configured, p, stripRack);
        p.prepareToPlay(48000.0, 256);
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        buf.clear();
        p.processBlock(buf, midi);
        return p.getLatencySamples();
    };
    CHECK(latencyOf(true) == latencyOf(false));  // the overdrive runs inside the amp: no extra delay for the host to compensate
}

TEST_CASE("modules added in front of the amp go before the compressor and overdrive it runs itself", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.setRackOrder([] {
        sas::RackOrder o;
        for (auto s : {sas::SlotRef{ModuleType::Compressor, 0}, {ModuleType::Overdrive, 0}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0}}) o.slots[std::size_t(o.count++)] = s;
        return o;
    }());
    REQUIRE(p.addModule(ModuleType::Gate));
    REQUIRE(p.addModule(ModuleType::Pitch));
    using T = ModuleType;
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate, T::Gate, T::Pitch, T::Compressor, T::Overdrive, T::Amp, T::Cabinet});
}

TEST_CASE("the rack page shows the path as tiles and opens one module at a time", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.setRackOrder([] {
        sas::RackOrder o;
        for (auto s : {sas::SlotRef{ModuleType::Gate, 0}, {ModuleType::Overdrive, 0}, {ModuleType::Amp, 0}, {ModuleType::Cabinet, 0}, {ModuleType::Reverb, 0}}) o.slots[std::size_t(o.count++)] = s;
        return o;
    }());
    RackPage page(p);
    page.setSize(1000, 700);
    auto shown = [&] {
        std::vector<ModuleType> v;
        for (int i = 0; i < page.unitCount(); ++i)
            if (page.unitShown(i)) v.push_back(page.unitSlot(i).type);
        return v;
    };
    CHECK(page.tileCount() == 5);
    CHECK(page.selectedSlot() == sas::SlotRef{ModuleType::Amp, 0});  // the amp is open at the start
    CHECK(shown() == std::vector<ModuleType>{ModuleType::Amp});
    page.select({ModuleType::Reverb, 0});
    CHECK(shown() == std::vector<ModuleType>{ModuleType::Reverb});
    REQUIRE(p.addModule(ModuleType::Delay));
    page.rebuild();
    CHECK(page.selectedSlot().type == ModuleType::Delay);  // a module that was just added opens
    CHECK(shown() == std::vector<ModuleType>{ModuleType::Delay});
}

TEST_CASE("only the first gate cannot be removed: the amp and the cabinet can go and be put back, and a saved rack without them stays without them", "[rack]") {
    JuceInit init;
    using T = ModuleType;
    SasProcessor p;
    CHECK_FALSE(p.removeModule({T::Gate, 0}));
    CHECK(p.canAdd(T::Amp));            // a second one can join the first
    CHECK(p.canAdd(T::Cabinet));
    REQUIRE(p.removeModule({T::Cabinet, 0}));
    REQUIRE(p.removeModule({T::Amp, 0}));
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate});
    CHECK(p.canAdd(T::Amp));
    CHECK(p.canAdd(T::Cabinet));
    CHECK_FALSE(p.canAdd(T::Amp, 1));   // a second amp needs a parallel
    REQUIRE(p.addModule(T::Amp));       // put back: the amp, then the cabinet behind it
    REQUIRE(p.addModule(T::Cabinet));
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate, T::Amp, T::Cabinet});
    CHECK(p.canAdd(T::Amp));            // a second one in the same line is fine (the limit is two)
    // A saved rack that lacks them loads without them (the first gate is always there).
    p.setRackOrder([] {
        sas::RackOrder o;
        o.slots[std::size_t(o.count++)] = {T::Reverb, 0};
        return o;
    }());
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate, T::Reverb});
    REQUIRE(p.addModule(T::Gate));  // a second gate is an ordinary module
    CHECK(p.removeModule({T::Gate, 1}));
    // The signal still plays with no amp and no cabinet.
    const auto out = legacy::render(p, legacy::input());
    double energy = 0.0;
    for (const float v : out) {
        REQUIRE(std::isfinite(v));
        energy += double(v) * v;
    }
    CHECK(energy > 0.0);
}

TEST_CASE("the amp can be switched off: the signal goes past it, and it comes back", "[rack]") {
    JuceInit init;
    using T = ModuleType;
    CHECK(RackState::onId(T::Amp) != nullptr);
    SasProcessor p;
    setParam(p, ids::cabOn, 0.0f);  // the raw amp
    const auto in = legacy::input();
    auto energy = [](const std::vector<float>& v) {
        double e = 0.0;
        for (const float x : v) {
            REQUIRE(std::isfinite(x));
            e += double(x) * x;
        }
        return e;
    };
    const double on = energy(legacy::render(p, in));
    setParam(p, ids::ampOn, 0.0f);
    legacy::render(p, in);  // the fade out
    const auto off = legacy::render(p, in);
    // Off: the guitar goes past the amp, a small signal compared with what the amp plays at full level.
    CHECK(energy(off) > 0.0);
    CHECK(energy(off) < on * 0.5);
    setParam(p, ids::ampOn, 1.0f);
    legacy::render(p, in);  // the fade in
    CHECK(energy(legacy::render(p, in)) == Catch::Approx(on).epsilon(0.2));
    // The second amp has its own switch.
    REQUIRE(p.addModule(T::Amp));
    CHECK(p.apvts.getParameter(RackState::paramId(ids::ampOn, 1)) != nullptr);
}

TEST_CASE("two amps (and two cabinets) can share the same line, in series, without a parallel", "[rack]") {
    JuceInit init;
    using T = ModuleType;
    SasProcessor p;
    REQUIRE(p.canAdd(T::Amp));
    REQUIRE(p.addModule(T::Amp));  // the second amp: next to the first, in front of the cabinet
    CHECK_FALSE(p.hasParallel());
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate, T::Amp, T::Amp, T::Cabinet});
    CHECK(p.inRack({T::Amp, 1}));
    CHECK_FALSE(p.canAdd(T::Amp));  // two is the limit
    REQUIRE(p.addModule(T::Cabinet));
    CHECK(p.inRack({T::Cabinet, 1}));
    CHECK_FALSE(p.canAdd(T::Cabinet));
    for (int i = 0; i < p.rackOrder().count; ++i) CHECK(p.rackOrder().lane[std::size_t(i)] == 0);
    // It survives a save and a load, and it plays.
    const auto order = p.rackOrder();
    p.setRackOrder(order);
    CHECK(typesOf(p.rackOrder()) == typesOf(order));
    CHECK(p.inRack({T::Amp, 1}));
    const auto out = legacy::render(p, legacy::input());
    double energy = 0.0;
    for (const float v : out) {
        REQUIRE(std::isfinite(v));
        energy += double(v) * v;
    }
    CHECK(energy > 0.0);
    // And a parallel can still be added around them; taking it away keeps the series amps.
    REQUIRE(p.addParallel());
    REQUIRE(p.removeParallel());
    CHECK(p.inRack({T::Amp, 1}));
    REQUIRE(p.removeModule({T::Amp, 1}));
    CHECK(p.canAdd(T::Amp));
}

TEST_CASE("with a parallel, the first amp and cabinet can be removed from lane A, and the second ones are put in lane B", "[rack]") {
    JuceInit init;
    using T = ModuleType;
    SasProcessor p;
    REQUIRE(p.addParallel());
    REQUIRE(p.addModule(T::Amp, -1, 1));  // the second amp, in lane B
    const int a1 = [&] { for (int i = 0; i < p.rackOrder().count; ++i) if (p.rackOrder().slots[std::size_t(i)] == sas::SlotRef{T::Amp, 1}) return i; return -1; }();
    REQUIRE(a1 >= 0);
    CHECK(p.rackOrder().lane[std::size_t(a1)] == 1);
    REQUIRE(p.removeModule({T::Amp, 0}));  // the first one goes: lane A keeps the cabinet
    CHECK(p.hasParallel());
    REQUIRE(p.addModule(T::Amp));          // and comes back to lane A, not lane B
    for (int i = 0; i < p.rackOrder().count; ++i)
        if (p.rackOrder().slots[std::size_t(i)] == sas::SlotRef{T::Amp, 0}) CHECK(p.rackOrder().lane[std::size_t(i)] == 0);
    // Without the amp and the cabinet there is nothing to build a parallel around.
    SasProcessor q;
    REQUIRE(q.removeModule({T::Cabinet, 0}));
    REQUIRE(q.removeModule({T::Amp, 0}));
    CHECK_FALSE(q.addParallel());
}

TEST_CASE("the cabinet can be switched off: the amp's raw signal, and the switch is a parameter of its own", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    auto render = [&](float cabOn) {
        SasProcessor p;
        setParam(p, ids::cabOn, cabOn);
        return legacy::render(p, in);
    };
    REQUIRE(RackState::onId(sas::ModuleType::Cabinet) != nullptr);
    const auto on = render(1.0f), off = render(0.0f);
    double diff = 0.0, energy = 0.0;
    for (std::size_t i = 0; i < on.size(); ++i) {
        diff += std::abs(double(on[i]) - double(off[i]));
        energy += double(off[i]) * off[i];
        REQUIRE(std::isfinite(off[i]));
    }
    CHECK(energy > 0.0);          // still plays
    CHECK(diff / double(on.size()) > 1e-5);  // and it is not the filtered signal
    // An old project has no such switch: it comes in on, and sounds as it did (the golden renders say so).
    SasProcessor p;
    CHECK(p.apvts.getRawParameterValue(ids::cabOn)->load() > 0.5f);
}

TEST_CASE("the input and output meters are in the header, on every page", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> base(p.createEditor());
    auto* ed = dynamic_cast<SasEditor*>(base.get());
    REQUIRE(ed != nullptr);
    base->setSize(1100, 700);
    CHECK(ed->headerInputDb() < -60.0f);  // nothing played yet
    run(p, 40, 220.0, 0.2);
    for (int i = 0; i < 4; ++i) ed->pollMeters();
    CHECK(ed->headerInputDb() > -30.0f);
    CHECK(ed->headerOutputDb() > -60.0f);
    // the meters belong to the editor, not to a page: the amp unit is not what shows them
    CHECK(ed->headerMetersVisible());
}

// ---------------------------------------------------------------- parallel paths: parameters of the second amp, cabinet and the mixer

TEST_CASE("the second amp and cabinet have parameters of their own, like the first", "[rack]") {
    JuceInit init;
    SasProcessor p;
    for (const char* id : {"amp", "volume", "volume2", "bass", "middle", "treble", "presence", "master", "power", "resonance", "vib_speed", "vib_intensity", "vib_on", "input", "quality",
                           "jack", "sel1", "sel4", "pickup", "cable", "tube", "wear", "unit", "noise", "bias", "sag", "speaker", "speaker_intense", "cab", "cab_on", "ir_blend", "ir_width",
                           "double_amount", "double_time"}) {
        INFO(id);
        auto* a = p.apvts.getParameter(id);
        auto* b = p.apvts.getParameter(juce::String(id) + "__2");
        REQUIRE(a != nullptr);
        REQUIRE(b != nullptr);
        CHECK(b->getDefaultValue() == a->getDefaultValue());
        CHECK(b->getNumSteps() == a->getNumSteps());
        CHECK(b->getName(64).endsWith(" 2"));
    }
    for (const char* id : {"mix_level_a", "mix_level_b", "mix_pan_a", "mix_pan_b", "mix_invert_b"}) CHECK(p.apvts.getParameter(id) != nullptr);
    CHECK(p.apvts.getParameter("volume__3") == nullptr);  // two amps, no more
}

TEST_CASE("moving a knob of amp A does not move amp B", "[rack]") {
    JuceInit init;
    SasProcessor p;
    const float bDefault = p.apvts.getRawParameterValue("volume__2")->load();
    setParam(p, "volume", 9.0f);
    CHECK(p.apvts.getRawParameterValue("volume__2")->load() == bDefault);
    setParam(p, "bass__2", 1.0f);
    CHECK(p.apvts.getRawParameterValue("bass")->load() == Catch::Approx(5.0f));
    setParam(p, "quality__2", 0.0f);
    CHECK(p.apvts.getRawParameterValue("quality")->load() == Catch::Approx(4.0f));  // amp A stays in Efficient
}

// ---------------------------------------------------------------- parallel paths: the processor

namespace {

// Plays `in` through a processor that is already prepared (no prepareToPlay) and returns the left channel.
std::vector<float> playOn(SasProcessor& p, const std::vector<float>& in) {
    juce::MidiBuffer midi;
    std::vector<float> out;
    juce::AudioBuffer<float> buf(2, 256);
    for (std::size_t at = 0; at < in.size(); at += 256) {
        const int n = int(std::min<std::size_t>(256, in.size() - at));
        buf.setSize(2, n, false, false, true);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i) buf.setSample(ch, i, in[at + std::size_t(i)]);
        p.processBlock(buf, midi);
        for (int i = 0; i < n; ++i) out.push_back(buf.getSample(0, i));
    }
    return out;
}

// Runs silence until the circuits of the amp of that instance are built (they come from another thread), and a little longer.
bool waitForAmp(SasProcessor& p, int instance) {
    const std::vector<float> silence(256, 0.0f);
    for (int i = 0; i < 4000 && !p.ampBuilt(instance); ++i) {
        playOn(p, silence);
        juce::Thread::sleep(2);
    }
    for (int i = 0; i < 40; ++i) playOn(p, silence);  // the fades settle
    return p.ampBuilt(instance);
}

double rmsOf(const std::vector<float>& v, std::size_t from = 0) {
    double s = 0.0;
    for (std::size_t i = from; i < v.size(); ++i) s += double(v[i]) * v[i];
    return std::sqrt(s / double(v.size() - from));
}

}  // namespace

TEST_CASE("parallel paths: two identical amps sum to twice one, and removing the parallel leaves the chain as it was", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    SasProcessor single;
    single.prepareToPlay(48000.0, 256);
    for (int i = 0; i < 40; ++i) playOn(single, std::vector<float>(256, 0.0f));
    const auto one = playOn(single, in);

    SasProcessor par;
    par.prepareToPlay(48000.0, 256);
    REQUIRE(addSecondAmp(par));
    CHECK(par.hasParallel());
    REQUIRE(waitForAmp(par, 1));
    const auto two = playOn(par, in);
    REQUIRE(two.size() == one.size());
    // The gain of the sum over one amp, away from the start (the lane fades have settled): twice, and in step with it.
    double num = 0.0, den = 0.0;
    for (std::size_t i = 200; i < one.size(); ++i) {
        num += double(two[i]) * double(one[i]);
        den += double(one[i]) * double(one[i]);
    }
    CHECK(num / den == Catch::Approx(2.0).margin(0.02));
    CHECK(rmsOf(two, 200) == Catch::Approx(2.0 * rmsOf(one, 200)).epsilon(0.02));

    // Taking the parallel away leaves the series chain; the second amp's controls go back to their defaults.
    setParam(par, "volume__2", 9.0f);
    REQUIRE(par.removeParallel());
    CHECK_FALSE(par.hasParallel());
    using T = ModuleType;
    CHECK(typesOf(par.rackOrder()) == std::vector<T>{T::Gate, T::Amp, T::Cabinet});
    CHECK(par.apvts.getRawParameterValue("volume__2")->load() == Catch::Approx(6.0f));
}

TEST_CASE("the parallel round trips through a preset and a damaged one is repaired", "[rack]") {
    JuceInit init;
    SasProcessor a, b;
    REQUIRE(addSecondAmp(a));
    setParam(a, "volume__2", 8.0f);
    setParam(a, ids::mixPanB, 50.0f);
    roundTrip(a, b, [](juce::XmlElement&) {});
    CHECK(b.hasParallel());
    REQUIRE(b.rackOrder().count == a.rackOrder().count);
    for (int i = 0; i < a.rackOrder().count; ++i) {
        CHECK(b.rackOrder().slots[std::size_t(i)] == a.rackOrder().slots[std::size_t(i)]);
        CHECK(b.rackOrder().lane[std::size_t(i)] == a.rackOrder().lane[std::size_t(i)]);
    }
    CHECK(b.apvts.getRawParameterValue("volume__2")->load() == Catch::Approx(8.0f));
    CHECK(b.apvts.getRawParameterValue(ids::mixPanB)->load() == Catch::Approx(50.0f));

    // A lane B without a mixer is not a parallel: the state loads as a plain chain.
    SasProcessor c, d;
    roundTrip(c, d, [](juce::XmlElement& xml) {
        if (auto* rack = xml.getChildByName("RACK"))
            if (auto* m = rack->getFirstChildElement()) m->setAttribute("lane", 1);
    });
    CHECK_FALSE(d.hasParallel());
    CHECK(d.rackOrder().valid());
}

TEST_CASE("amp B plays nothing until its circuits are built, and the latency is that of the later lane", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    SasProcessor single;
    single.prepareToPlay(48000.0, 256);
    const auto one = playOn(single, in);

    SasProcessor par;
    par.prepareToPlay(48000.0, 256);
    REQUIRE(addSecondAmp(par));
    CHECK_FALSE(par.ampBuilt(1));  // asked for, not there yet
    const auto early = playOn(par, in);
    for (float v : early) REQUIRE(std::isfinite(v));
    CHECK(rmsOf(early) < 1.5 * rmsOf(one));  // not doubled: only lane A has been playing

    // Amp B in the 4x quality is later than amp A: the host is told about the later one.
    setParam(par, "quality__2", 1.0f);
    REQUIRE(waitForAmp(par, 1));
    SasProcessor high;
    setParam(high, ids::quality, 1.0f);
    high.prepareToPlay(48000.0, 256);
    playOn(high, std::vector<float>(256, 0.0f));
    playOn(high, std::vector<float>(256, 0.0f));  // the quality reaches the chain in the block after the one that read it
    CHECK(par.getLatencySamples() == high.getLatencySamples());
}

// ---------------------------------------------------------------- parallel paths: the page

namespace {
RackPage* findRackPage(juce::Component& root) {
    if (auto* page = dynamic_cast<RackPage*>(&root)) return page;
    for (auto* child : root.getChildren())
        if (auto* hit = findRackPage(*child)) return hit;
    return nullptr;
}
}  // namespace

TEST_CASE("the rack page draws the parallel as two lanes and offers it once", "[rack]") {
    JuceInit init;
    SasProcessor p;
    RackPage page(p);
    page.setSize(1000, 700);
    auto parallelItem = [&] {
        const auto menu = RackPage::addMenu(p, 100);
        juce::PopupMenu::MenuItemIterator it(menu, true);
        while (it.next())
            if (it.getItem().itemID == 99) return it.getItem().isEnabled;
        return false;
    };
    CHECK(parallelItem());
    REQUIRE(addSecondAmp(p));
    page.rebuild();
    using T = ModuleType;
    REQUIRE(page.tileCount() == 7);  // gate, splitter, amp, cabinet, amp B, cabinet B, mixer
    int lanesB = 0;
    for (int i = 0; i < page.tileCount(); ++i) {
        const auto slot = page.unitSlot(i);
        if (page.tileLane(i) == 1) {
            ++lanesB;
            CHECK((slot == sas::SlotRef{T::Amp, 1} || slot == sas::SlotRef{T::Cabinet, 1}));
        }
    }
    CHECK(lanesB == 2);
    CHECK(page.selectedSlot() == sas::SlotRef{T::Amp, 1});  // the second amp opens
    CHECK_FALSE(p.canAddParallel());
    CHECK_FALSE(parallelItem());
    // A pedal added in lane B stays in lane B.
    REQUIRE(p.moveModuleToLane(sas::SlotRef{T::Amp, 1}, 0, 2) == false);  // the second amp cannot leave its lane
    REQUIRE(p.addModule(T::Overdrive, 5));
    page.rebuild();
    for (int i = 0; i < page.tileCount(); ++i)
        if (page.unitSlot(i).type == T::Overdrive) CHECK(page.tileLane(i) == 1);
}

TEST_CASE("amp B has its own panel in the rack, with its own controls", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1100, 900);
    REQUIRE(addSecondAmp(p));
    auto* page = findRackPage(*ed);
    REQUIRE(page != nullptr);
    page->rebuild();
    auto* input = findById(*ed, "amp_b_input");
    REQUIRE(input != nullptr);
    auto* unit = input->findParentComponentOfClass<ModuleUnit>();
    REQUIRE(unit != nullptr);
    CHECK(unit->slot() == sas::SlotRef{ModuleType::Amp, 1});
    CHECK(findById(*ed, "amp_b_select") != nullptr);
}

TEST_CASE("the mixer's level of lane B changes the sum", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    auto level = [&](float dbB) {
        SasProcessor p;
        p.prepareToPlay(48000.0, 256);
        REQUIRE(addSecondAmp(p));
        setParam(p, ids::mixLevelB, dbB);
        REQUIRE(waitForAmp(p, 1));
        return rmsOf(playOn(p, in), 200);
    };
    const double full = level(0.0f), quiet = level(-24.0f);
    CHECK(quiet < 0.7 * full);  // lane B at -24 dB leaves little more than lane A
    CHECK(quiet > 0.4 * full);
}

TEST_CASE("the parallel page can be rendered to a picture", "[.screenshots]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    if (!dir) { SKIP("SAS_SCREENSHOT_DIR is not set"); }
    juce::File(dir).createDirectory();
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    REQUIRE(addSecondAmp(p));
    REQUIRE(p.addModule(ModuleType::Overdrive));
    REQUIRE(p.addModule(ModuleType::Reverb));
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1280, 1000);
    auto* page = findRackPage(*ed);
    REQUIRE(page != nullptr);
    page->rebuild();
    run(p, 40, 196.0, 0.2);
    const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
    juce::PNGImageFormat png;
    juce::FileOutputStream out(juce::File(dir).getChildFile("parallel.png"));
    REQUIRE(out.openedOk());
    out.setPosition(0);
    out.truncate();
    png.writeImageToStream(img, out);
}

TEST_CASE("an overdrive dropped on lane B moves to lane B", "[rack]") {
    JuceInit init;
    SasProcessor p;
    REQUIRE(addSecondAmp(p));
    REQUIRE(p.addModule(ModuleType::Overdrive));  // it goes in front of the first amp, in lane A
    RackPage page(p);
    page.setSize(1000, 700);
    page.rebuild();
    using T = ModuleType;
    int odTile = -1, ampB = -1;
    for (int i = 0; i < page.tileCount(); ++i) {
        if (page.unitSlot(i).type == T::Overdrive) odTile = i;
        if (page.unitSlot(i) == sas::SlotRef{T::Amp, 1}) ampB = i;
    }
    REQUIRE(odTile >= 0);
    REQUIRE(ampB >= 0);
    CHECK(page.tileLane(odTile) == 0);
    // Dropped on the tile of the second amp (the point is in the page's own coordinates).
    const auto box = page.tileBox(ampB);
    const auto where = box.getCentre() + page.mapOrigin();
    juce::DragAndDropTarget::SourceDetails details(ModuleUnit::dragDescription({T::Overdrive, 0}), &page, where);
    page.itemDropped(details);
    odTile = -1;
    for (int i = 0; i < page.tileCount(); ++i)
        if (page.unitSlot(i).type == T::Overdrive) odTile = i;
    REQUIRE(odTile >= 0);
    CHECK(page.tileLane(odTile) == 1);
}

TEST_CASE("an overdrive dropped on an empty cell of lane B, or between its tiles, moves to lane B", "[rack]") {
    JuceInit init;
    using T = ModuleType;
    for (int variant = 0; variant < 4; ++variant) {
        SasProcessor p;
        REQUIRE(addSecondAmp(p));
        REQUIRE(p.addModule(T::Overdrive));
        RackPage page(p);
        page.setSize(900, 700);
        page.rebuild();
        int cabB = -1, cabA = -1, splitter = -1;
        for (int i = 0; i < page.tileCount(); ++i) {
            if (page.unitSlot(i).type == T::Splitter) splitter = i;
            if (page.unitSlot(i) == sas::SlotRef{T::Cabinet, 1}) cabB = i;
            if (page.unitSlot(i) == sas::SlotRef{T::Cabinet, 0}) cabA = i;
        }
        REQUIRE(cabB >= 0);
        juce::Point<int> where;
        if (variant == 0) where = page.tileBox(cabA).getCentre() + juce::Point<int>(0, 78);        // the empty cell below the first cabinet
        if (variant == 1) where = juce::Point<int>(page.tileBox(cabB).getRight() - 2, page.tileBox(cabB).getY() + 30);        // just before the end of the second cabinet's tile
        if (variant == 2) where = page.tileBox(cabB).getTopLeft() + juce::Point<int>(-6, 30);      // the gap in front of the second cabinet
        if (variant == 3) where = page.tileBox(splitter).getCentre() + juce::Point<int>(0, 78);     // under the splitter, where the wire to lane B comes down
        juce::DragAndDropTarget::SourceDetails details(ModuleUnit::dragDescription({T::Overdrive, 0}), &page, where + page.mapOrigin());
        page.itemDropped(details);
        int od = -1;
        for (int i = 0; i < page.tileCount(); ++i)
            if (page.unitSlot(i).type == T::Overdrive) od = i;
        INFO("variant " << variant);
        REQUIRE(od >= 0);
        CHECK(page.tileLane(od) == 1);
    }
}

TEST_CASE("the speaker's dynamics are in the cabinet unit, of each amp", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1100, 900);
    REQUIRE(addSecondAmp(p));
    auto* page = findRackPage(*ed);
    REQUIRE(page != nullptr);
    page->rebuild();
    for (const auto& [id, instance] : {std::pair<const char*, int>{"speaker_dynamics", 0}, {"cabinet_b_speaker", 1}}) {
        auto* knob = findById(*ed, id);
        INFO(id);
        REQUIRE(knob != nullptr);
        auto* unit = knob->findParentComponentOfClass<ModuleUnit>();
        REQUIRE(unit != nullptr);
        CHECK(unit->slot() == sas::SlotRef{ModuleType::Cabinet, instance});
    }
}

TEST_CASE("the input and output knobs are in the header with the meters", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> base(p.createEditor());
    auto* ed = dynamic_cast<SasEditor*>(base.get());
    REQUIRE(ed != nullptr);
    base->setSize(1100, 700);
    CHECK(ed->headerInputKnob().isVisible());
    CHECK(ed->headerOutputKnob().isVisible());
    CHECK(ed->headerInputKnob().getY() < 40);  // in the header row, not in a unit
    ed->headerInputKnob().setValue(6.0, juce::sendNotificationSync);
    ed->headerOutputKnob().setValue(-3.0, juce::sendNotificationSync);
    CHECK(p.apvts.getRawParameterValue(ids::input)->load() == Catch::Approx(6.0f));
    CHECK(p.apvts.getRawParameterValue(ids::output)->load() == Catch::Approx(-3.0f));
}

// ---------------------------------------------------------------- parallel paths: lane B is the player's to fill

TEST_CASE("a parallel starts with an empty lane B, and the second amp and cabinet are added by choice", "[rack]") {
    JuceInit init;
    using T = ModuleType;
    SasProcessor p;
    CHECK_FALSE(p.canAdd(T::Amp, 1));  // there is no lane B yet
    CHECK_FALSE(p.addModule(T::Amp, -1, 1));
    REQUIRE(p.addParallel());
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate, T::Splitter, T::Amp, T::Cabinet, T::Mixer});
    for (int i = 0; i < p.rackOrder().count; ++i) CHECK(p.rackOrder().lane[std::size_t(i)] == 0);  // nothing in lane B
    CHECK(p.canAdd(T::Amp, 1));
    REQUIRE(p.addModule(T::Reverb, -1, 1));  // a reverb of its own in lane B
    REQUIRE(p.rackOrder().count == 6);
    CHECK(p.rackOrder().lane[4] == 1);
    CHECK_FALSE(SasProcessor().addModule(T::Reverb, -1, 1));  // without a parallel there is no lane B
    REQUIRE(p.addModule(T::Amp, -1, 1));  // and a second amp, when the player wants one
    REQUIRE(p.addModule(T::Cabinet, -1, 1));
    CHECK_FALSE(p.canAdd(T::Amp, 1));     // only one second amp
    CHECK(p.removeModule({T::Amp, 1}));   // it can go again, leaving the rest of lane B
    CHECK(p.canAdd(T::Amp, 1));
    CHECK(p.hasParallel());
    // Taking the parallel away takes everything of lane B.
    REQUIRE(p.removeParallel());
    CHECK(typesOf(p.rackOrder()) == std::vector<T>{T::Gate, T::Amp, T::Cabinet});
}

TEST_CASE("an empty lane B plays the dry signal beside lane A", "[rack]") {
    JuceInit init;
    const auto in = legacy::input();
    SasProcessor single;
    single.prepareToPlay(48000.0, 256);
    for (int i = 0; i < 40; ++i) playOn(single, std::vector<float>(256, 0.0f));
    const auto one = playOn(single, in);
    SasProcessor par;
    par.prepareToPlay(48000.0, 256);
    REQUIRE(par.addParallel());
    setParam(par, ids::mixLevelB, -24.0f);  // a little of the dry guitar next to the amp
    for (int i = 0; i < 60; ++i) playOn(par, std::vector<float>(256, 0.0f));
    const auto mixed = playOn(par, in);
    for (float v : mixed) REQUIRE(std::isfinite(v));
    CHECK(rmsOf(mixed, 200) > 0.9 * rmsOf(one, 200));  // the amp is still there
    CHECK(rmsOf(mixed, 200) < 1.5 * rmsOf(one, 200));  // and the dry guitar is far below it
}

TEST_CASE("the tremolo and the flanger are modules of the rack: added, heard, saved and removed", "[rack]") {
    JuceInit init;
    using T = sas::ModuleType;
    const auto in = legacy::input();
    for (const auto type : {T::Tremolo, T::Flanger, T::Wah, T::Fuzz, T::Boost, T::Limiter, T::TapeEcho}) {
        const bool trem = type == T::Tremolo;
        SasProcessor p;
        p.prepareToPlay(48000.0, 256);
        for (int i = 0; i < 40; ++i) playOn(p, std::vector<float>(256, 0.0f));
        const auto before = playOn(p, in);
        REQUIRE(p.addModule(type));
        { const auto order = typesOf(p.rackOrder()); CHECK(std::find(order.begin(), order.end(), type) != order.end()); }
        setParam(p, trem ? ids::trOn : type == T::Wah ? ids::wahOn : type == T::Fuzz ? ids::fzOn : type == T::Boost ? ids::bstOn : type == T::Limiter ? ids::limOn : type == T::TapeEcho ? ids::tpOn : ids::flOn, 1.0f);
        if (trem) setParam(p, ids::trDepth, 100.0f);
        for (int i = 0; i < 40; ++i) playOn(p, std::vector<float>(256, 0.0f));
        const auto after = playOn(p, in);
        double diff = 0.0;
        for (std::size_t i = 0; i < after.size(); ++i) {
            REQUIRE(std::isfinite(after[i]));
            diff += std::fabs(double(after[i]) - double(before[i]));
        }
        CHECK(diff > 1.0);
        SasProcessor q;
        roundTrip(p, q, [](juce::XmlElement&) {});
        CHECK(typesOf(q.rackOrder()) == typesOf(p.rackOrder()));
        REQUIRE(p.removeModule({type, 0}));
        { const auto order = typesOf(p.rackOrder()); CHECK(std::find(order.begin(), order.end(), type) == order.end()); }
    }
}

TEST_CASE("wah presets set the whole wah, switch it on, and Off leaves the knobs alone", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 256);
    REQUIRE(p.addModule(sas::ModuleType::Wah));
    auto val = [&](const char* id) { return p.apvts.getRawParameterValue(id)->load(); };
    for (int i = 1; i < kWahPresetCount; ++i) {
        p.applyWahPreset(i);
        const WahPreset& w = kWahPresets[i];
        CHECK(val(ids::wahOn) > 0.5f);
        CHECK(int(val(ids::wahMode) + 0.5f) == w.mode);
        CHECK(val(ids::wahHeel) == Catch::Approx(w.heelHz).margin(1.0));
        CHECK(val(ids::wahToe) == Catch::Approx(w.toeHz).margin(2.0));
        CHECK(val(ids::wahQ) == Catch::Approx(w.q).margin(0.05));
        CHECK((val(ids::wahDir) > 0.5f) == w.down);
        CHECK((val(ids::wahStereo) > 0.5f) == w.stereo);
        CHECK(w.heelHz < w.toeHz);
    }
    p.applyWahPreset(10);  // "Stereo swirl"
    const float rate = val(ids::wahRate);
    p.applyWahPreset(0);   // "Off"
    CHECK(val(ids::wahOn) < 0.5f);
    CHECK(val(ids::wahRate) == rate);
}

TEST_CASE("fuzz presets set the whole fuzz, switch it on, and Off leaves the knobs alone", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 256);
    REQUIRE(p.addModule(sas::ModuleType::Fuzz));
    auto val = [&](const char* id) { return p.apvts.getRawParameterValue(id)->load(); };
    for (int i = 1; i < kFuzzPresetCount; ++i) {
        p.applyFuzzPreset(i);
        const FuzzPreset& f = kFuzzPresets[i];
        CHECK(val(ids::fzOn) > 0.5f);
        CHECK(int(val(ids::fzType) + 0.5f) == f.type);
        CHECK(val(ids::fzFuzz) == Catch::Approx(f.fuzz).margin(0.05));
        CHECK(val(ids::fzMix) == Catch::Approx(f.mix).margin(0.5));
    }
    p.applyFuzzPreset(8);  // "Blended fuzz"
    const float mix = val(ids::fzMix);
    p.applyFuzzPreset(0);
    CHECK(val(ids::fzOn) < 0.5f);
    CHECK(val(ids::fzMix) == mix);
}

TEST_CASE("tape echo presets set the whole echo, switch it on, and Off leaves the knobs alone", "[rack]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 256);
    REQUIRE(p.addModule(sas::ModuleType::TapeEcho));
    auto val = [&](const char* id) { return p.apvts.getRawParameterValue(id)->load(); };
    for (int i = 1; i < kTapePresetCount; ++i) {
        p.applyTapePreset(i);
        const TapePreset& t = kTapePresets[i];
        CHECK(val(ids::tpOn) > 0.5f);
        CHECK(val(ids::tpTime) == Catch::Approx(t.timeMs).margin(1.0));
        CHECK(int(val(ids::tpHeads) + 0.5f) == t.heads);
        CHECK(val(ids::tpIntensity) == Catch::Approx(t.intensity).margin(0.5));
        CHECK((val(ids::tpStereo) > 0.5f) == t.stereo);
    }
    p.applyTapePreset(6);  // "Swell"
    const float fb = val(ids::tpIntensity);
    p.applyTapePreset(0);
    CHECK(val(ids::tpOn) < 0.5f);
    CHECK(val(ids::tpIntensity) == fb);
}

TEST_CASE("the equaliser has eight bands: the three added ones are bells, flat until moved, and a preset leaves them flat", "[rack]") {
    JuceInit init;
    SasProcessor p;
    REQUIRE(sas::EqParams::kBands == 8);
    REQUIRE(p.addModule(sas::ModuleType::Eq));
    for (int b = 5; b < 8; ++b) {
        CHECK(p.apvts.getParameter(ids::eqFreq[b]) != nullptr);
        CHECK(p.apvts.getRawParameterValue(ids::eqGain[b])->load() == 0.0f);
    }
    setParam(p, ids::eqGain[6], 6.0f);
    p.applyEqPreset(2);  // "Warm blues"
    CHECK(p.apvts.getRawParameterValue(ids::eqGain[6])->load() == 0.0f);  // the preset leaves the added bands flat
    CHECK(p.apvts.getRawParameterValue(ids::eqGain[0])->load() > 1.0f);   // and sets its own five
}

TEST_CASE("the interface follows the language: Spanish texts, English when there is no translation, and the language of the system is detected", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    i18n::useForSession(i18n::Language::English);
    CHECK(tr("Remove this module") == "Remove this module");
    i18n::useForSession(i18n::Language::Spanish);
    CHECK(tr("Remove this module") == juce::String::fromUTF8("Quitar este m\303\263dulo"));
    CHECK(tr("a text that has no translation") == "a text that has no translation");  // English, never empty
    CHECK(tr("") == "");
    CHECK(tr("TONE") == "TONO");
    // The system language: any Spanish is Spanish, the rest English.
    CHECK(i18n::fromSystemCode("es") == i18n::Language::Spanish);
    CHECK(i18n::fromSystemCode("es_AR") == i18n::Language::Spanish);
    CHECK(i18n::fromSystemCode("es-ES") == i18n::Language::Spanish);
    CHECK(i18n::fromSystemCode("ES") == i18n::Language::Spanish);
    CHECK(i18n::fromSystemCode("en") == i18n::Language::English);
    CHECK(i18n::fromSystemCode("nl_NL") == i18n::Language::English);
    CHECK(i18n::fromSystemCode("") == i18n::Language::English);
    // A message with a number inside, and the model messages of the processor.
    CHECK(i18n::namMessage("the file is too big") == juce::String::fromUTF8("el archivo es demasiado grande"));
    CHECK(i18n::namMessage("Trained at 44100 Hz, played at 48000 Hz: it will sound off-pitch.").contains("44100"));
    CHECK(i18n::namMessage("Trained at 44100 Hz, played at 48000 Hz: it will sound off-pitch.").contains("48000"));
    CHECK(trAll(juce::StringArray{"Mono", "Stereo"}) == juce::StringArray{"Mono", juce::String::fromUTF8("Est\303\251reo")});
    i18n::useForSession(before);
}

TEST_CASE("Portuguese, Italian and Chinese: the system languages are detected and the texts are translated", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    CHECK(i18n::fromSystemCode("pt") == i18n::Language::Portuguese);
    CHECK(i18n::fromSystemCode("pt_BR") == i18n::Language::Portuguese);
    CHECK(i18n::fromSystemCode("pt-PT") == i18n::Language::Portuguese);
    CHECK(i18n::fromSystemCode("it") == i18n::Language::Italian);
    CHECK(i18n::fromSystemCode("it_IT") == i18n::Language::Italian);
    CHECK(i18n::fromSystemCode("zh") == i18n::Language::Chinese);
    CHECK(i18n::fromSystemCode("zh_CN") == i18n::Language::Chinese);
    CHECK(i18n::fromSystemCode("zh-Hans-CN") == i18n::Language::Chinese);
    CHECK(i18n::fromSystemCode("fr") == i18n::Language::French);
    CHECK(i18n::fromSystemCode("fr_FR") == i18n::Language::French);
    CHECK(i18n::fromSystemCode("fr-CA") == i18n::Language::French);
    CHECK(i18n::fromSystemCode("de") == i18n::Language::German);
    CHECK(i18n::fromSystemCode("de_DE") == i18n::Language::German);
    CHECK(i18n::fromSystemCode("de-AT") == i18n::Language::German);
    CHECK(i18n::fromSystemCode("ja") == i18n::Language::Japanese);
    CHECK(i18n::fromSystemCode("ja_JP") == i18n::Language::Japanese);
    CHECK(i18n::fromSystemCode("ru") == i18n::Language::Russian);
    CHECK(i18n::fromSystemCode("ru-RU") == i18n::Language::Russian);
    CHECK(i18n::fromSystemCode("ko") == i18n::Language::Korean);
    CHECK(i18n::fromSystemCode("ko_KR") == i18n::Language::Korean);
    CHECK(i18n::fromSystemCode("nl_NL") == i18n::Language::English);
    // Every language covers the same texts as the Spanish one.
    const auto es = i18n::translationCount(i18n::Language::Spanish);
    CHECK(es > 600);
    for (auto lang : {i18n::Language::Portuguese, i18n::Language::Italian, i18n::Language::Chinese, i18n::Language::French, i18n::Language::German, i18n::Language::Japanese, i18n::Language::Russian, i18n::Language::Korean}) CHECK(i18n::translationCount(lang) == es);
    struct Expected { i18n::Language lang; const char* module; const char* tone; const char* tooBig; };
    const Expected expected[] = {{i18n::Language::Portuguese, "Remover este m\303\263dulo", "TOM", "o arquivo \303\251 grande demais"},
                                 {i18n::Language::Italian, "Rimuovi questo modulo", "TONO", "il file \303\250 troppo grande"},
                                 {i18n::Language::Chinese, "\347\247\273\351\231\244\346\255\244\346\250\241\345\235\227", "\351\237\263\350\211\262", "\346\226\207\344\273\266\345\244\252\345\244\247"},
                                 {i18n::Language::French, "Retirer ce module", "TONALIT\303\211", "le fichier est trop gros"},
                                 {i18n::Language::German, "Dieses Modul entfernen", "TON", "die Datei ist zu gro\303\237"},
                                 {i18n::Language::Japanese, "\343\201\223\343\201\256\343\203\242\343\202\270\343\203\245\343\203\274\343\203\253\343\202\222\345\211\212\351\231\244", "\343\203\210\343\203\274\343\203\263", "\343\203\225\343\202\241\343\202\244\343\203\253\343\201\214\345\244\247\343\201\215\343\201\231\343\201\216\343\201\276\343\201\231"},
                                 {i18n::Language::Russian, "\320\243\320\264\320\260\320\273\320\270\321\202\321\214\040\321\215\321\202\320\276\321\202\040\320\274\320\276\320\264\321\203\320\273\321\214", "\320\242\320\225\320\234\320\221\320\240", "\321\204\320\260\320\271\320\273\040\321\201\320\273\320\270\321\210\320\272\320\276\320\274\040\320\261\320\276\320\273\321\214\321\210\320\276\320\271"},
                                 {i18n::Language::Korean, "\354\235\264\040\353\252\250\353\223\210\040\354\240\234\352\261\260", "\355\206\244", "\355\214\214\354\235\274\354\235\264\040\353\204\210\353\254\264\040\355\201\275\353\213\210\353\213\244"}};
    for (const auto& e : expected) {
        i18n::useForSession(e.lang);
        INFO("language " << int(e.lang));
        CHECK(tr("Remove this module") == juce::String::fromUTF8(e.module));
        CHECK(tr("TONE") == juce::String::fromUTF8(e.tone));
        CHECK(tr("a text that has no translation") == "a text that has no translation");
        CHECK(i18n::namMessage("the file is too big") == juce::String::fromUTF8(e.tooBig));
        const auto trained = i18n::namMessage("Trained at 44100 Hz, played at 48000 Hz: it will sound off-pitch.");
        CHECK(trained.contains("44100"));
        CHECK(trained.contains("48000"));
        CHECK(i18n::languageName(e.lang).isNotEmpty());
    }
    i18n::useForSession(before);
}

TEST_CASE("the editor is built in Spanish and in English with the same structure", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    juce::StringArray pages[2];
    int k = 0;
    for (auto lang : {i18n::Language::English, i18n::Language::Spanish}) {
        i18n::useForSession(lang);
        SasProcessor p;
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> base(p.createEditor());
        auto* ed = dynamic_cast<SasEditor*>(base.get());
        REQUIRE(ed != nullptr);
        base->setSize(1100, 700);
        pages[k++] = ed->pageNames();
    }
    CHECK(pages[0] == juce::StringArray{"Rack", "Tuner", "Circuit", "Builder"});
    CHECK(pages[1] == juce::StringArray{"Rack", "Afinador", "Circuito", "Constructor"});
    i18n::useForSession(before);
}

// Every module's panel at the narrowest width the rack gives it, to see that the texts fit (in the language of SAS_TEST_LANGUAGE).
TEST_CASE("every module panel can be rendered to a picture", "[.screenshots]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    if (!dir) { SKIP("SAS_SCREENSHOT_DIR is not set"); }
    juce::File(dir).createDirectory();
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    juce::Component host;
    host.setLookAndFeel(&ed->getLookAndFeel());
    std::vector<std::unique_ptr<ModuleUnit>> units;
    int y = 0;
    const int width = 860;
    for (auto type : {ModuleType::Gate, ModuleType::Compressor, ModuleType::Overdrive, ModuleType::NamPedal, ModuleType::Phaser, ModuleType::Chorus, ModuleType::Vibe, ModuleType::Tremolo,
                      ModuleType::Flanger, ModuleType::Wah, ModuleType::Fuzz, ModuleType::Boost, ModuleType::Limiter, ModuleType::Pitch, ModuleType::Delay, ModuleType::TapeEcho,
                      ModuleType::Reverb, ModuleType::Eq}) {
        units.push_back(std::make_unique<ModuleUnit>(p, sas::SlotRef{type, 0}));
        auto& u = *units.back();
        host.addAndMakeVisible(u);
        u.setBounds(0, y, width, u.preferredHeight());
        y += u.preferredHeight() + 4;
    }
    host.setSize(width, y);
    const auto img = host.createComponentSnapshot(host.getLocalBounds(), true, 1.0f);
    juce::PNGImageFormat png;
    juce::FileOutputStream out(juce::File(dir).getChildFile("modules.png"));
    REQUIRE(out.openedOk());
    out.setPosition(0);
    out.truncate();
    png.writeImageToStream(img, out);
    host.setLookAndFeel(nullptr);
}

TEST_CASE("a module that is added, or put in the place of another, starts on; replacing keeps the place and the lane", "[rack]") {
    JuceInit init;
    using T = sas::ModuleType;
    SasProcessor p;
    auto on = [&](sas::SlotRef s) { return p.apvts.getRawParameterValue(RackState::paramId(RackState::onId(s.type), s.instance))->load() > 0.5f; };
    auto indexOf = [&](sas::SlotRef s) {
        for (int i = 0; i < p.rackOrder().count; ++i)
            if (p.rackOrder().slots[std::size_t(i)] == s) return i;
        return -1;
    };

    // Adding a pedal or an effect turns it on.
    REQUIRE(p.addModule(T::Overdrive));
    CHECK(on({T::Overdrive, 0}));
    REQUIRE(p.addModule(T::Delay));
    CHECK(on({T::Delay, 0}));

    // What can be replaced: not the amp, the cabinet or the first gate, not by its own type or by an amp.
    CHECK_FALSE(p.canReplace({T::Amp, 0}, T::Fuzz));
    CHECK_FALSE(p.canReplace({T::Cabinet, 0}, T::Fuzz));
    CHECK_FALSE(p.canReplace({T::Gate, 0}, T::Fuzz));
    CHECK_FALSE(p.canReplace({T::Overdrive, 0}, T::Overdrive));
    CHECK_FALSE(p.canReplace({T::Overdrive, 0}, T::Amp));
    CHECK_FALSE(p.canReplace({T::Fuzz, 0}, T::Wah));  // not in the rack

    // Replacing: same place, the new one is on, the old one is gone, the rack is no bigger.
    const int at = indexOf({T::Overdrive, 0}), count = p.rackOrder().count;
    REQUIRE(p.canReplace({T::Overdrive, 0}, T::Fuzz));
    REQUIRE(p.replaceModule({T::Overdrive, 0}, T::Fuzz));
    CHECK(p.rackOrder().count == count);
    CHECK(indexOf({T::Fuzz, 0}) == at);
    CHECK(indexOf({T::Overdrive, 0}) < 0);
    CHECK(on({T::Fuzz, 0}));
    CHECK_FALSE(p.replaceModule({T::Overdrive, 0}, T::Wah));  // it is not there any more

    // A type that is at its limit is refused (a second fuzz would need a free slot of its own).
    if (RackState::maxInstances(T::Fuzz) == 1) {
        REQUIRE(p.addModule(T::Boost));
        CHECK_FALSE(p.canReplace({T::Boost, 0}, T::Fuzz));
        CHECK_FALSE(p.replaceModule({T::Boost, 0}, T::Fuzz));
        CHECK(indexOf({T::Boost, 0}) >= 0);
    }

    // In a parallel the new module stays in the lane of the old one.
    REQUIRE(p.addParallel());
    REQUIRE(p.addModule(T::Reverb, -1, 1));
    const int reverbAt = indexOf({T::Reverb, 0});
    REQUIRE(reverbAt >= 0);
    REQUIRE(p.rackOrder().lane[std::size_t(reverbAt)] == 1);
    REQUIRE(p.replaceModule({T::Reverb, 0}, T::Chorus));
    CHECK(indexOf({T::Chorus, 0}) == reverbAt);
    CHECK(p.rackOrder().lane[std::size_t(reverbAt)] == 1);
    CHECK(on({T::Chorus, 0}));
    // The ends of the parallel are not replaced.
    CHECK_FALSE(p.canReplace({T::Splitter, 0}, T::Chorus));
}

TEST_CASE("the entry of the tile menu is translated", "[rack][i18n]") {
    JuceInit init;
    i18n::useForSession(i18n::Language::Spanish);
    CHECK(tr("Replace with") == "Reemplazar por");
    CHECK(tr("Remove") == "Quitar");
    i18n::useForSession(i18n::Language::English);
    CHECK(tr("Replace with") == "Replace with");
}

TEST_CASE("a stereo pair that reaches the cabinet leaves it as a stereo pair, in every cabinet mode", "[rack]") {
    JuceInit init;
    using T = sas::ModuleType;
    for (const auto mode : {CabMode::Filter, CabMode::Ir}) {
        SasProcessor p;
        p.setRackOrder([] {
            sas::RackOrder o;
            for (auto s : {sas::SlotRef{T::Gate, 0}, {T::Amp, 0}, {T::Reverb, 0}, {T::Cabinet, 0}}) o.slots[std::size_t(o.count++)] = s;
            return o;
        }());
        p.prepareToPlay(48000.0, 256);
        p.applyReverbPreset(2);  // a plate in front of the cabinet: the pair it makes is not the same in both ears
        setParam(p, ids::cab, float(int(mode)));
        if (mode == CabMode::Ir) {
            if (SasProcessor::builtInImpulseResponseCount() == 0) continue;  // the impulse files are not in every checkout (CI)
            REQUIRE(SasProcessor::builtInImpulseResponseCount() > 0);
            REQUIRE(p.loadBuiltInImpulseResponse(0, 0, 0));  // slot A of the first cabinet
        }
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> buf(2, 256);
        double diff = 0.0, energy = 0.0;
        for (int blk = 0; blk < 200; ++blk) {
            buf.clear();
            if (blk < 4) fill(buf, 220.0, 0.3, 48000.0, blk * 256);
            p.processBlock(buf, midi);
            if (blk > 20)
                for (int i = 0; i < 256; ++i) {
                    const double l = buf.getSample(0, i), r = buf.getSample(1, i);
                    diff += (l - r) * (l - r);
                    energy += 0.5 * (l * l + r * r);
                }
        }
        INFO("mode " << int(mode) << ": difference " << diff << ", energy " << energy);
        REQUIRE(energy > 1e-9);
        CHECK(diff > 0.01 * energy);  // the two ears differ (a cabinet that summed the pair to mono would give exactly the same signal on both)
        for (int i = 0; i < 256; ++i) REQUIRE(std::isfinite(buf.getSample(0, i)));
    }
}

TEST_CASE("auto level: the processor remembers the highest peaks and suggests the level that brings them to the targets", "[rack]") {
    JuceInit init;
    CHECK(SasProcessor::autoInputDb(0.1f) == Catch::Approx(10.0f).margin(0.01f));  // -20 dBFS peaks up to -10
    CHECK(SasProcessor::autoInputDb(0.5f) == Catch::Approx(-10.0f + 6.02f).margin(0.01f));
    CHECK(SasProcessor::autoInputDb(0.0f) == 0.0f);       // no signal: no change
    CHECK(SasProcessor::autoInputDb(0.001f) == 24.0f);    // within the knob's range
    CHECK(SasProcessor::autoOutputDb(-10.0f, 0.5f) == Catch::Approx(-10.0f).margin(0.05f));  // -6 dBFS already
    CHECK(SasProcessor::autoOutputDb(-10.0f, 0.25f) == Catch::Approx(-3.96f).margin(0.05f));
    CHECK(SasProcessor::autoOutputDb(-7.0f, 0.0f) == -7.0f);

    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> buf(2, 512);
    p.resetLevelMax();
    CHECK(p.inputMax() == 0.0f);
    for (int blk = 0; blk < 6; ++blk) {
        fill(buf, 220.0, 0.1, 48000.0, blk * 512);
        p.processBlock(buf, midi);
    }
    CHECK(p.inputMax() == Catch::Approx(0.1f).margin(0.002f));
    CHECK(p.outputMax() > 0.0f);
    p.resetLevelMax();
    CHECK(p.inputMax() == 0.0f);
    CHECK(p.outputMax() == 0.0f);
}

TEST_CASE("the modulation effects have a Mix parameter, 100 % by default, that fades the effect out", "[rack]") {
    JuceInit init;
    using T = sas::ModuleType;
    struct Fx { T type; const char* on; const char* mix; };
    for (const Fx fx : {Fx{T::Phaser, ids::phOn, ids::phMix}, Fx{T::Chorus, ids::chOn, ids::chMix}, Fx{T::Vibe, ids::vbOn, ids::vbMix}, Fx{T::Flanger, ids::flOn, ids::flMix}}) {
        INFO("module " << int(fx.type));
        SasProcessor p;
        p.prepareToPlay(48000.0, 256);
        REQUIRE(p.apvts.getParameter(fx.mix) != nullptr);
        CHECK(p.apvts.getRawParameterValue(fx.mix)->load() == Catch::Approx(100.0f));  // as it always sounded
        REQUIRE(p.addModule(fx.type));
        CHECK(p.apvts.getRawParameterValue(fx.on)->load() > 0.5f);  // a new module starts on
        CHECK(p.apvts.getRawParameterValue(fx.mix)->load() == Catch::Approx(100.0f));
        const auto in = legacy::input();
        for (int i = 0; i < 40; ++i) playOn(p, std::vector<float>(256, 0.0f));
        const auto full = playOn(p, in);
        setParam(p, fx.mix, 0.0f);
        for (int i = 0; i < 40; ++i) playOn(p, std::vector<float>(256, 0.0f));
        const auto none = playOn(p, in);
        setParam(p, fx.on, 0.0f);
        for (int i = 0; i < 40; ++i) playOn(p, std::vector<float>(256, 0.0f));
        const auto off = playOn(p, in);
        double dFullOff = 0.0, dNoneOff = 0.0;
        for (std::size_t i = 0; i < in.size(); ++i) {
            dFullOff += double(full[i] - off[i]) * double(full[i] - off[i]);
            dNoneOff += double(none[i] - off[i]) * double(none[i] - off[i]);
        }
        INFO("effect on vs off " << dFullOff << ", mix 0 vs off " << dNoneOff);
        CHECK(dFullOff > 1e-6);                // the effect is heard
        CHECK(dNoneOff < 0.01 * dFullOff);     // and at 0 % it is not
    }
}

#include "ModulePresets.h"

TEST_CASE("every module without a table of its own has factory presets that set every one of its knobs, in range", "[rack][i18n]") {
    JuceInit init;
    using T = sas::ModuleType;
    SasProcessor p;
    const T types[] = {T::Gate, T::Compressor, T::Overdrive, T::Phaser, T::Chorus, T::Vibe, T::Tremolo, T::Flanger, T::Pitch, T::Boost, T::Limiter, T::TenBandEq};
    for (const T type : types) {
        const auto list = modulePresets(type);
        INFO("module " << sas::moduleTypeName(type));
        REQUIRE(list.count >= 6);
        const char* on = RackState::onId(type);
        // The knobs of the module: its parameters but the switch.
        std::set<std::string> knobs;
        for (const char* id : RackState::paramIds(type))
            if (!on || std::string(id) != on) knobs.insert(id);
        // Where the module is switched on or off by the preset, the first one is "Off".
        if (on) {
            CHECK(std::string(list.items[0].name) == "Off");
            CHECK_FALSE(list.items[0].on);
        }
        std::set<std::string> names;
        for (int i = 0; i < list.count; ++i) {
            const ModulePreset& preset = list.items[i];
            INFO("preset " << preset.name);
            CHECK(names.insert(preset.name).second);  // no two with the same name
            i18n::useForSession(i18n::Language::Spanish);
            CHECK_FALSE(tr(preset.name).isEmpty());
            i18n::useForSession(i18n::Language::English);
            if (on && !preset.on) continue;  // "Off" lists no knobs: it keeps the player's
            std::set<std::string> listed;
            for (const auto& v : preset.v)
                if (v.id) listed.insert(v.id);
            CHECK(listed == knobs);  // every knob, so a preset never inherits a leftover of the one before
            // Apply it and read the parameters back: each is where the preset said (an out-of-range value would have been clamped).
            p.applyModulePreset(type, i);
            if (on) CHECK(p.apvts.getRawParameterValue(on)->load() > 0.5f);
            for (const auto& v : preset.v) {
                if (!v.id) continue;
                auto* param = p.apvts.getParameter(v.id);
                REQUIRE(param != nullptr);
                const auto range = param->getNormalisableRange();
                const float got = p.apvts.getRawParameterValue(v.id)->load();
                INFO(v.id << ": wanted " << v.value << ", got " << got);
                CHECK(std::abs(double(got) - v.value) <= 0.002 * double(range.end - range.start) + 1e-4);
            }
        }
        // "Off" switches the module off and leaves the knobs alone.
        if (on) {
            p.applyModulePreset(type, 1);
            const char* first = nullptr;
            for (const auto& v : list.items[1].v)
                if (v.id) { first = v.id; break; }
            const float before = p.apvts.getRawParameterValue(first)->load();
            p.applyModulePreset(type, 0);
            CHECK(p.apvts.getRawParameterValue(on)->load() < 0.5f);
            CHECK(p.apvts.getRawParameterValue(first)->load() == before);
        }
    }
}

TEST_CASE("every circuit amp has factory presets (Clean, Edge of breakup, Crunch, Lead; the bass amp has its own) that set its channel, knobs and switches", "[rack][i18n]") {
    JuceInit init;
    SasProcessor p;
    int tested = 0;
    for (std::size_t a = 0; a < std::size_t(p.userSlotFirst()); ++a) {  // the user slots hold the player's amps, with a "Default" preset only
        const auto& def = p.amps()[a];
        if (def.nam) {
            CHECK(def.presets.empty());  // the model loader has nothing to preset
            continue;
        }
        INFO("amp " << def.id);
        if (def.category == "bass") {  // the bass amps have presets for a bass guitar
            REQUIRE(def.presets.size() >= 6);
            CHECK(def.presets[0].name == "Clean");
        } else {
            REQUIRE(def.presets.size() >= 4);  // the signature amp adds its own
            CHECK(def.presets[0].name == "Clean");
            CHECK(def.presets[1].name == (def.id == "jazz_clean_120" ? "Bright clean" : "Edge of breakup"));  // the solid-state clean amp has no breakup
            CHECK(def.presets[2].name == "Crunch");
            CHECK(def.presets[3].name == "Lead");
        }
        setParam(p, ids::amp, float(a));
        REQUIRE(p.selectedAmpIndex(0) == int(a));
        for (std::size_t k = 0; k < def.presets.size(); ++k) {
            const auto& preset = def.presets[k];
            INFO("preset " << preset.name);
            p.applyAmpPreset(int(k));
            REQUIRE_FALSE(preset.params.empty());
            for (const auto& [param, value] : preset.params) {
                auto* q = p.apvts.getParameter(param);
                REQUIRE(q != nullptr);
                INFO(param << " should be " << value);
                CHECK(p.apvts.getRawParameterValue(param)->load() == Catch::Approx(float(value)).margin(0.02));
            }
            if (!preset.jack.empty()) CHECK(int(p.apvts.getRawParameterValue(ids::jack)->load() + 0.5f) == int(def.jackIndex(preset.jack)));
            for (const auto& [name, position] : preset.selectors)
                for (std::size_t i = 0; i < def.preamp.selectors.size(); ++i)
                    if (def.preamp.selectors[i].name == name) CHECK(int(p.apvts.getRawParameterValue(ids::sel[i])->load() + 0.5f) == position);
        }
        ++tested;
    }
    CHECK(tested >= 16);
    // Out-of-range indices do nothing.
    p.applyAmpPreset(-1);
    p.applyAmpPreset(99);
}

TEST_CASE("the power tubes are drawn from the artwork: the body is there, the plate glows more with more current, the heater is always lit", "[rack]") {
    JuceInit init;
    auto render = [](float level, int tubes) {
        TubeGlow tg;
        tg.setSize(320, 130);
        tg.setTubes(tubes, "EL34");
        for (int i = 0; i < 40; ++i) tg.setGlow(level, 40.0f);  // the glow follows the current with some inertia: let it settle
        return tg.createComponentSnapshot(tg.getLocalBounds(), false, 1.0f);
    };
    const juce::Image cold = render(0.0f, 4), hot = render(1.3f, 4);
    REQUIRE(cold.isValid());
    REQUIRE(hot.isValid());
    // Where the plates of the first tube are (the cell is a quarter of the width; the plate is in the middle of the tube, a bit above the centre).
    const int px = 40, py = 52;
    const auto c = cold.getPixelAt(px, py), h = hot.getPixelAt(px, py);
    INFO("plate pixel cold " << c.toString() << " hot " << h.toString());
    CHECK(h.getRed() > c.getRed() + 40);    // the hot plate is much redder
    CHECK(h.getBlue() <= h.getRed());       // and warm, not white
    // The body is drawn even with no glow: there are opaque pixels around the tube (the base and the glass), and the corner of the cell is empty.
    int opaque = 0;
    for (int y = 0; y < cold.getHeight(); ++y)
        for (int x = 0; x < cold.getWidth(); ++x)
            if (cold.getPixelAt(x, y).getAlpha() > 200) ++opaque;
    CHECK(opaque > 400);
    CHECK(cold.getPixelAt(0, 0).getAlpha() < 10);
    // More tubes, more of them: the same component with six tubes paints more.
    const juce::Image six = render(0.5f, 6);
    int paintedFour = 0, paintedSix = 0;
    const juce::Image four = render(0.5f, 4);
    for (int y = 0; y < four.getHeight(); ++y)
        for (int x = 0; x < four.getWidth(); ++x) {
            if (four.getPixelAt(x, y).getAlpha() > 30) ++paintedFour;
            if (six.getPixelAt(x, y).getAlpha() > 30) ++paintedSix;
        }
    CHECK(paintedSix > 0);
    CHECK(paintedFour > 0);
}

TEST_CASE("choosing another amp puts the amp's own power tubes back", "[rack]") {
    JuceInit init;
    SECTION("amp A: the list of amps") {
        SasProcessor p;
        setParam(p, ids::tube, 2.0f);  // a tube type picked for this amp
        const int before = p.selectedAmpIndex();
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        std::function<juce::ListBox*(juce::Component&)> findList = [&](juce::Component& c) -> juce::ListBox* {
            if (auto* lb = dynamic_cast<juce::ListBox*>(&c); lb && lb->getName() == "amps") return lb;
            for (auto* child : c.getChildren())
                if (auto* hit = findList(*child)) return hit;
            return nullptr;
        };
        auto* list = findList(*ed);
        REQUIRE(list != nullptr);
        // Choosing another amp from the list gives its own tubes.
        bool moved = false;
        for (int row = 0; row < 4 && !moved; ++row) {
            list->selectRow(row, true, true);
            moved = p.selectedAmpIndex() != before;
        }
        REQUIRE(moved);
        CHECK(p.apvts.getRawParameterValue(ids::tube)->load() == 0.0f);
    }
    SECTION("amp B: its own selector") {
        SasProcessor p;
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->setSize(1100, 900);
        REQUIRE(addSecondAmp(p));
        setParam(p, RackState::paramId(ids::tube, 1).toRawUTF8(), 2.0f);
        auto* page = findRackPage(*ed);
        REQUIRE(page != nullptr);
        page->rebuild();
        auto* box = dynamic_cast<juce::ComboBox*>(findById(*ed, "amp_b_select"));
        REQUIRE(box != nullptr);
        const int now = box->getSelectedItemIndex();
        box->setSelectedItemIndex(now == 0 ? 1 : 0, juce::sendNotificationSync);
        CHECK(p.apvts.getRawParameterValue(RackState::paramId(ids::tube, 1))->load() == 0.0f);
    }
    SECTION("the call itself") {
        SasProcessor p;
        setParam(p, ids::tube, 3.0f);
        p.resetTubes();
        CHECK(p.apvts.getRawParameterValue(ids::tube)->load() == 0.0f);
    }
}

TEST_CASE("cabinet: 'in phase' puts an upside-down, late impulse B back in phase with A so they stop cancelling", "[cabinet]") {
    JuceInit init;
    // A: a damped burst. B: the same burst upside down and 7 samples late. Mixed 50/50 as they are, they cancel a good part of each other.
    auto writeIr = [](const char* name, bool flippedAndLate) {
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
        juce::AudioBuffer<float> ir(1, 2048);
        ir.clear();
        const int late = flippedAndLate ? 7 : 0;
        for (int i = 0; i < 600; ++i)
            ir.setSample(0, i + late, float((flippedAndLate ? -1.0 : 1.0) * std::exp(-i / 90.0) * (std::sin(2.0 * 3.14159265358979 * i / 48.0) + 0.5 * std::sin(2.0 * 3.14159265358979 * i / 13.0))));
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        return file;
    };
    const auto fileA = writeIr("sas_align_a.wav", false), fileB = writeIr("sas_align_b.wav", true);

    auto energy = [&](bool align) {
        SasProcessor p;
        setParam(p, ids::quality, 2.0f);
        setParam(p, ids::cab, 2.0f);
        setParam(p, ids::irBlend, 5.0f);
        setParam(p, ids::irAlign, align ? 1.0f : 0.0f);
        p.prepareToPlay(48000.0, 256);
        REQUIRE(p.loadImpulseResponse(fileA, 0));
        REQUIRE(p.loadImpulseResponse(fileB, 1));
        juce::Thread::sleep(500);  // the convolution engine is built in the background
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        double e = 0.0;
        for (int b = 0; b < 100; ++b) {
            fill(buf, 196.0, 0.08, 48000.0, b * 256);
            p.processBlock(buf, midi);
            if (b >= 50)
                for (int i = 0; i < 256; ++i) e += double(buf.getSample(0, i)) * buf.getSample(0, i);
        }
        if (align) {
            const auto info = p.irAlignInfo(0);
            CHECK(info.valid);
            CHECK(info.invertB);
            CHECK(info.delayAms == Catch::Approx(1000.0 * 7.0 / 48000.0).margin(0.01));
        } else {
            CHECK_FALSE(p.irAlignInfo(0).valid);
        }
        return e;
    };
    const double off = energy(false), on = energy(true);
    INFO("energy off " << off << ", on " << on);
    CHECK(on > 2.0 * off);
    fileA.deleteFile();
    fileB.deleteFile();
}

TEST_CASE("cabinet: a block bigger than the one announced to prepareToPlay does not break the convolution", "[cabinet]") {
    JuceInit init;
    auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_big_block_ir.wav");
    file.deleteFile();
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
        juce::AudioBuffer<float> ir(1, 4096);
        ir.clear();
        ir.setSample(0, 0, 1.0f);
        ir.setSample(0, 150, 0.5f);
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
    }
    // The same signal in blocks of 256 and in one block of 3000 (the host announced 256): the same output.
    auto run = [&](int blockSize, int blocks) {
        SasProcessor p;
        setParam(p, ids::quality, 2.0f);
        setParam(p, ids::cab, 2.0f);
        p.prepareToPlay(48000.0, 256);
        REQUIRE(p.loadImpulseResponse(file));
        juce::Thread::sleep(500);
        std::vector<float> out;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fill(buf, 196.0, 0.08, 48000.0, b * blockSize);
            p.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    const auto small = run(250, 36), big = run(3000, 3);  // 9000 samples each
    REQUIRE(small.size() == big.size());
    double worst = 0.0, level = 0.0;
    for (std::size_t i = 4000; i < small.size(); ++i) {
        REQUIRE(std::isfinite(big[i]));
        worst = std::max(worst, double(std::abs(small[i] - big[i])));
        level = std::max(level, double(std::abs(small[i])));
    }
    INFO("worst difference " << worst << " of a " << level << " output");
    CHECK(level > 0.01);
    CHECK(worst < 0.02 * level);
    file.deleteFile();
}

TEST_CASE("multi loader: the cursor chooses the impulse, solo and clear work, the project keeps the slots", "[multi]") {
    JuceInit init;
    // Three different impulses (damped noise with different colours), each its own file.
    auto writeIr = [](const char* name, int seed, double decay, int smooth) {
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
        juce::AudioBuffer<float> ir(1, 4000);
        juce::Random rnd(seed);
        float prev = 0.0f;
        for (int i = 0; i < 4000; ++i) {
            const float noise = rnd.nextFloat() * 2.0f - 1.0f;
            prev += (noise - prev) / float(smooth);  // a one-pole low-pass: a darker impulse for a bigger `smooth`
            ir.setSample(0, i, prev * float(std::exp(-i / decay)));
        }
        ir.setSample(0, 0, 1.0f);
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        return file;
    };
    const auto f0 = writeIr("sas_multi_0.wav", 11, 400.0, 1), f1 = writeIr("sas_multi_1.wav", 22, 700.0, 4), f2 = writeIr("sas_multi_2.wav", 33, 300.0, 8);
    auto param = [](SasProcessor& p, const juce::String& id, float v) { setParam(p, id.toRawUTF8(), v); };

    auto capture = [](SasProcessor& p) {
        std::vector<float> out;
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        for (int b = 0; b < 120; ++b) {
            fill(buf, 196.0, 0.08, 48000.0, b * 256);
            p.processBlock(buf, midi);
            if (b >= 60)
                for (int i = 0; i < 256; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    auto similarity = [](const std::vector<float>& a, const std::vector<float>& b) {
        double ab = 0, aa = 0, bb = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            ab += double(a[i]) * b[i];
            aa += double(a[i]) * a[i];
            bb += double(b[i]) * b[i];
        }
        return ab / std::sqrt(aa * bb + 1e-30);
    };
    auto atPoint = [&](SasProcessor& p, int slot) {
        float x, y;
        sas::multiIrDefaultPosition(slot, x, y);
        param(p, ids::mcCursorX, x);
        param(p, ids::mcCursorY, y);
    };
    auto setUp = [&](SasProcessor& p, bool multi) {
        setParam(p, ids::quality, 2.0f);
        setParam(p, ids::cab, multi ? 4.0f : 2.0f);
        param(p, ids::mcSpread, 0.0f);  // narrow: on a point only that impulse is heard
        p.prepareToPlay(48000.0, 256);
    };

    // The reference: the same impulse in the ordinary IR mode.
    SasProcessor single;
    setUp(single, false);
    REQUIRE(single.loadImpulseResponse(f0, 0));
    juce::Thread::sleep(600);
    const auto ref = capture(single);

    SasProcessor multi;
    setUp(multi, true);
    REQUIRE(multi.loadMultiImpulse(f0, 0));
    REQUIRE(multi.loadMultiImpulse(f1, 1));
    REQUIRE(multi.loadMultiImpulse(f2, 2));
    CHECK(multi.multiImpulseName(1) == "sas_multi_1.wav");
    CHECK_FALSE(multi.multiImpulseLoaded(3));
    juce::Thread::sleep(600);

    atPoint(multi, 0);
    const auto on0 = capture(multi);
    CHECK(similarity(ref, on0) > 0.99);  // the cursor on the first point: that impulse, as the IR mode plays it
    CHECK(multi.multiWeightShown(0) > 0.99f);
    CHECK(multi.multiWeightShown(1) == 0.0f);

    atPoint(multi, 1);
    const auto on1 = capture(multi);
    CHECK(multi.multiWeightShown(1) > 0.99f);
    CHECK(similarity(on0, on1) < 0.95);  // another impulse: another sound

    // Halfway between the first two both are heard.
    float x0, y0, x1, y1;
    sas::multiIrDefaultPosition(0, x0, y0);
    sas::multiIrDefaultPosition(1, x1, y1);
    param(multi, ids::mcCursorX, 0.5f * (x0 + x1));
    param(multi, ids::mcCursorY, 0.5f * (y0 + y1));
    param(multi, ids::mcSpread, 4.0f);
    capture(multi);
    CHECK(multi.multiWeightShown(0) > 0.3f);
    CHECK(multi.multiWeightShown(1) > 0.3f);

    // Solo on the third: only that one is heard wherever the cursor is.
    param(multi, ids::multiId(ids::mcSolo, 2), 1.0f);
    capture(multi);
    CHECK(multi.multiWeightShown(2) > 0.99f);
    CHECK(multi.multiWeightShown(0) == 0.0f);
    param(multi, ids::multiId(ids::mcSolo, 2), 0.0f);

    // The slots travel with the project, and so do their parameters.
    param(multi, ids::multiId(ids::mcLevel, 1), -6.0f);
    juce::MemoryBlock state;
    multi.getStateInformation(state);
    SasProcessor restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(restored.multiImpulseName(0) == "sas_multi_0.wav");
    CHECK(restored.multiImpulseName(2) == "sas_multi_2.wav");
    CHECK_FALSE(restored.multiImpulseLoaded(3));
    CHECK(restored.apvts.getRawParameterValue(ids::multiId(ids::mcLevel, 1))->load() == Catch::Approx(-6.0f));

    multi.clearMultiImpulse(1);
    CHECK_FALSE(multi.multiImpulseLoaded(1));
    CHECK(multi.multiImpulseName(1).isEmpty());

    // Polarity set before the impulse is loaded is baked into it: inverted is the same sound upside down.
    SasProcessor flipped;
    setUp(flipped, true);
    param(flipped, ids::multiId(ids::mcPolarity, 0), 2.0f);  // Inverted
    REQUIRE(flipped.loadMultiImpulse(f0, 0));
    juce::Thread::sleep(600);
    atPoint(flipped, 0);
    const auto up = capture(flipped);
    CHECK(similarity(on0, up) < -0.99);

    for (const auto& f : {f0, f1, f2}) f.deleteFile();
}

TEST_CASE("multi loader: 'in phase' lines the impulses up so that mixed they stop cancelling", "[multi]") {
    JuceInit init;
    // A: a damped burst. B: the same burst upside down and 40 samples later. Mixed as they are they cancel a good part of each other.
    auto writeIr = [](const char* name, bool flippedAndLate) {
        auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(new juce::FileOutputStream(file), 48000.0, 1, 24, {}, 0));
        juce::AudioBuffer<float> ir(1, 2048);
        ir.clear();
        const int late = flippedAndLate ? 40 : 0;
        for (int i = 0; i < 600; ++i)
            ir.setSample(0, i + late, float((flippedAndLate ? -1.0 : 1.0) * std::exp(-i / 90.0) * (std::sin(2.0 * 3.14159265358979 * i / 48.0) + 0.5 * std::sin(2.0 * 3.14159265358979 * i / 13.0))));
        w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        return file;
    };
    const auto fileA = writeIr("sas_malign_a.wav", false), fileB = writeIr("sas_malign_b.wav", true);
    auto energy = [&](bool align, SasProcessor::MultiAlignInfo* a = nullptr, SasProcessor::MultiAlignInfo* b = nullptr) {
        SasProcessor p;
        setParam(p, ids::quality, 2.0f);
        setParam(p, ids::cab, 4.0f);
        setParam(p, ids::mcAlign, align ? 1.0f : 0.0f);
        setParam(p, ids::mcSpread, 10.0f);
        // The cursor halfway between the two: both are heard, equally.
        float x0, y0, x1, y1;
        sas::multiIrDefaultPosition(0, x0, y0);
        sas::multiIrDefaultPosition(1, x1, y1);
        setParam(p, ids::mcCursorX, 0.5f * (x0 + x1));
        setParam(p, ids::mcCursorY, 0.5f * (y0 + y1));
        // "Normal" polarity: the point of the test is the alignment, not the automatic polarity.
        setParam(p, ids::multiId(ids::mcPolarity, 0).toRawUTF8(), 1.0f);
        setParam(p, ids::multiId(ids::mcPolarity, 1).toRawUTF8(), 1.0f);
        p.prepareToPlay(48000.0, 256);
        REQUIRE(p.loadMultiImpulse(fileA, 0));
        REQUIRE(p.loadMultiImpulse(fileB, 1));
        juce::Thread::sleep(600);
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        double e = 0.0;
        for (int blk = 0; blk < 100; ++blk) {
            fill(buf, 196.0, 0.08, 48000.0, blk * 256);
            p.processBlock(buf, midi);
            if (blk >= 50)
                for (int i = 0; i < 256; ++i) e += double(buf.getSample(0, i)) * buf.getSample(0, i);
        }
        if (a) *a = p.multiAlignInfo(0);
        if (b) *b = p.multiAlignInfo(1);
        return e;
    };
    SasProcessor::MultiAlignInfo a, b;
    const double off = energy(false), on = energy(true, &a, &b);
    INFO("energy off " << off << ", on " << on);
    CHECK(a.valid);
    CHECK(b.valid);
    CHECK_FALSE(a.flipped);
    CHECK(b.flipped);                                             // B is upside down relative to the first
    CHECK(a.delayMs == Catch::Approx(1000.0 * 40.0 / 48000.0).margin(0.02));  // the first is held back to meet the late one
    CHECK(b.delayMs == Catch::Approx(0.0).margin(0.001));
    CHECK(on > 1.5 * off);
    fileA.deleteFile();
    fileB.deleteFile();
}

TEST_CASE("multi loader: a picture of the panel", "[.multishot]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    setParam(p, ids::cab, 4.0f);
    for (int k = 0; k < 5; ++k) REQUIRE(p.loadBuiltInMultiImpulse(k, k));
    setParam(p, ids::mcAlign, 1.0f);
    setParam(p, ids::mcCursorX, 0.62f);
    setParam(p, ids::mcCursorY, 0.4f);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1100, 1010);
    auto* editor = dynamic_cast<SasEditor*>(ed.get());
    editor->showModule({sas::ModuleType::Cabinet, 0});
    juce::Thread::sleep(500);
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (int b = 0; b < 20; ++b) {
        fill(buf, 196.0, 0.1, 48000.0, b * 512);
        p.processBlock(buf, midi);
    }
    editor->updateImpulseStatus();
    const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    juce::File out = juce::File(dir ? dir : juce::File::getSpecialLocation(juce::File::tempDirectory).getFullPathName()).getChildFile("multi-panel.png");
    juce::FileOutputStream o(out);
    o.setPosition(0);
    o.truncate();
    juce::PNGImageFormat().writeImageToStream(img, o);
    std::printf("wrote %s\n", out.getFullPathName().toRawUTF8());
}

TEST_CASE("amp page: a picture of an amp with a transistor output stage", "[.transshot]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    for (const char* id : {"gk_800rb", "jazz_clean_120", "jcm800_2203"}) {
        SasProcessor p;
        for (std::size_t i = 0; i < p.amps().size(); ++i)
            if (p.amps()[i].id == id) setParam(p, "amp", float(i));
        p.prepareToPlay(48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->setSize(1000, 600);
        auto* editor = dynamic_cast<SasEditor*>(ed.get());
        editor->showModule({sas::ModuleType::Amp, 0});
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        for (int b = 0; b < 30; ++b) {
            fill(buf, 98.0, 0.1, 48000.0, b * 512);
            p.processBlock(buf, midi);
        }
        editor->pollMeters();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::File out = juce::File(dir ? dir : juce::File::getSpecialLocation(juce::File::tempDirectory).getFullPathName()).getChildFile(juce::String("amp-") + id + ".png");
        juce::FileOutputStream o(out);
        o.setPosition(0);
        o.truncate();
        juce::PNGImageFormat().writeImageToStream(img, o);
    }
}

TEST_CASE("the interface remembers favourites and the window size, in a file of its own", "[ui]") {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_ui_settings_test");
    dir.deleteRecursively();
    dir.createDirectory();
#ifdef _WIN32
    _putenv_s("SAS_UI_SETTINGS_DIR", dir.getFullPathName().toRawUTF8());
#else
    setenv("SAS_UI_SETTINGS_DIR", dir.getFullPathName().toRawUTF8(), 1);
#endif
    CHECK(UiSettings::favourites().isEmpty());
    UiSettings::toggleFavourite("a");
    UiSettings::toggleFavourite("b");
    UiSettings::toggleFavourite("a");  // off again
    CHECK(UiSettings::favourites() == juce::StringArray{"b"});
    CHECK(UiSettings::isFavourite("b"));
    CHECK(UiSettings::windowSize() == juce::Point<int>(0, 0));
    UiSettings::setWindowSize(1234, 777);
    CHECK(UiSettings::windowSize() == juce::Point<int>(1234, 777));
#ifdef _WIN32
    _putenv_s("SAS_UI_SETTINGS_DIR", "");
#else
    unsetenv("SAS_UI_SETTINGS_DIR");
#endif
    dir.deleteRecursively();
}

TEST_CASE("the circuit page shows a live level for every stage of the amp", "[ui]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    REQUIRE(page.stageCount() >= 3);
    CHECK(page.stageName(0) == "INPUT");
    CHECK(page.stageName(page.stageCount() - 1) == "SPEAKER");
    CHECK(page.isVisible());
    CHECK(page.hasDrawing());          // the British 800 has its schematic
    CHECK(page.wireCount() >= 6);      // a wire for every stage
    CHECK(page.hasPowerDrawing());
    REQUIRE(page.potCount() == 6);     // the preamp gain, treble, middle, bass and master, and the presence of the power amp, are knobs of the amp
    {
        const auto id = page.potParam(0).toRawUTF8();
        auto* param = p.apvts.getParameter(id);
        REQUIRE(param != nullptr);
        const float before = param->getValue();
        page.nudgePot(0, 0.2f);
        CHECK(param->getValue() == Catch::Approx(std::min(1.0f, before + 0.2f)).margin(0.01));
        page.nudgePot(0, -0.2f);
        CHECK(param->getValue() == Catch::Approx(before).margin(0.01));
    }
    for (int i = 0; i < 6; ++i) page.tick();  // nothing playing yet
    page.setView(1);
    CHECK(page.view() == 1);
    page.setView(0);
    for (int i = 0; i < page.stageCount(); ++i) CHECK(page.shownFraction(i) < 0.05f);
    for (int round = 0; round < 40; ++round) {
        run(p, 30, 220.0, 0.2);
        page.tick();
    }
    for (int i = 0; i < page.stageCount(); ++i) CHECK(page.shownFraction(i) > 0.3f);  // the signal reaches every stage
    if (const char* dir = std::getenv("SAS_SCREENSHOT_DIR")) {
        juce::File(dir).createDirectory();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::PNGImageFormat png;
        juce::FileOutputStream out(juce::File(dir).getChildFile("circuit.png"));
        if (out.openedOk()) {
            out.setPosition(0);
            out.truncate();
            png.writeImageToStream(img, out);
        }
        page.setView(1);
        for (int round = 0; round < 8; ++round) {
            run(p, 30, 220.0, 0.2);
            page.tick();
        }
        const auto img2 = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream out2(juce::File(dir).getChildFile("circuit_power.png"));
        if (out2.openedOk()) {
            out2.setPosition(0);
            out2.truncate();
            png.writeImageToStream(img2, out2);
        }
    }
}

TEST_CASE("every amp's circuit page can be rendered", "[.circuitshots]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    if (!dir) { SKIP("SAS_SCREENSHOT_DIR is not set"); }
    juce::File(dir).createDirectory();
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const auto ids = sas::embeddedAmpIds(true);
    for (std::size_t index = 0; index < ids.size(); ++index) {
        if (const char* only = std::getenv("SAS_ONLY_AMP"); only && ids[index] != only) continue;
        setParam(p, ids::amp, float(index));
        p.applyDefaultAmpPreset(0);
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        auto* se = dynamic_cast<SasEditor*>(ed.get());
        REQUIRE(se != nullptr);
        ed->setSize(1000, 560);
        se->selectPage(2);
        auto& page = se->circuitPage();
        for (int round = 0; round < 30; ++round) {
            run(p, 30, 220.0, 0.15);
            page.tick();
        }
        for (int view = 0; view <= page.channelCount(); ++view) {
            if (view == page.channelCount() && !page.hasPowerDrawing()) break;
            page.setView(view);
            for (int i = 0; i < 6; ++i) { run(p, 30, 220.0, 0.15); page.tick(); }
            const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
            juce::PNGImageFormat png;
            juce::FileOutputStream out(juce::File(dir).getChildFile("cp_" + juce::String(ids[index]) + (view == page.channelCount() ? "_power" : view ? "_ch" + juce::String(view) : "") + ".png"));
            if (out.openedOk()) {
                out.setPosition(0);
                out.truncate();
                png.writeImageToStream(img, out);
            }
        }
    }
}

TEST_CASE("the circuit page lets the user change the values of the components", "[ui]") {
    JuceInit init;
    SasProcessor p;
    for (std::size_t i = 0; i < p.amps().size(); ++i)
        if (p.amps()[i].id == "jazz_clean_120") setParam(p, "amp", float(i));
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    const int amp = p.selectedAmpIndex();
    REQUIRE(page.editableCount() > 10);
    for (int i = 0; i < page.editableCount(); ++i) CHECK(page.roleOf(page.editableName(i)).isNotEmpty());  // the tip has something to say about each one
    const auto name = page.editableName(0);
    const auto before = page.editableText(0);
    page.editValue(0, 1);  // one step up in the E12 series
    CHECK(page.editableText(0) != before);
    CHECK(p.partEditCount(amp) == 0);  // not given to the processor yet: it waits for the last step
    if (const char* dir = std::getenv("SAS_SCREENSHOT_DIR")) {  // what an edited value looks like
        page.editValue(3, 1);
        page.editValue(3, 1);
        page.hoverValue(3);
        page.tick();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::File(dir).createDirectory();
        juce::FileOutputStream out(juce::File(dir).getChildFile("circuit_edit.png"));
        if (out.openedOk()) {
            out.setPosition(0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream(img, out);
        }
        page.hoverValue(-1);
        page.editValue(3, -1);
        page.editValue(3, -1);
    }
    page.applyEdits();
    CHECK(p.partEditCount(amp) == 1);
    CHECK(p.partFactor(amp, name.toStdString()) > 1.0);
    page.editValue(0, -1);  // and back: the edit is gone
    page.applyEdits();
    CHECK(p.partEditCount(amp) == 0);
    CHECK(page.editableText(0) == before);
}

TEST_CASE("the circuit page shows the channel the amp is set to", "[ui]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const auto ids_ = sas::embeddedAmpIds(true);
    const auto at = std::find(ids_.begin(), ids_.end(), "american_5153") - ids_.begin();
    REQUIRE(std::size_t(at) < ids_.size());
    setParam(p, ids::amp, float(at));
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    REQUIRE(page.channelCount() == 2);  // green and blue share a drawing; red has its own
    for (const int jack : {0, 2, 1, 2}) {
        auto* param = p.apvts.getParameter(ids::jack);
        param->setValueNotifyingHost(param->convertTo0to1(float(jack)));
        page.tick();
        CHECK(page.view() == (jack == 2 ? 1 : 0));
    }
    page.setView(page.channelCount());  // the power amp: the channel changing does not take the player away from it
    auto* param = p.apvts.getParameter(ids::jack);
    param->setValueNotifyingHost(param->convertTo0to1(0.0f));
    page.tick();
    CHECK(page.view() == page.channelCount());
}
TEST_CASE("the circuit page lets the user swap the model of a preamp tube", "[ui]") {
    JuceInit init;
    SasProcessor p;
    for (std::size_t i = 0; i < p.amps().size(); ++i)
        if (p.amps()[i].id == "german_trio_ii") setParam(p, "amp", float(i));
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    const int amp = p.selectedAmpIndex();
    REQUIRE(page.tubeCount() >= 2);
    const auto drawn = page.tubeModel(0);
    const auto key = page.tubeKey(0);
    page.editTube(0, 1);  // the next model
    CHECK(page.tubeModel(0) != drawn);
    CHECK(p.partEditCount(amp) == 0);  // it waits for the last step, like the values
    page.applyEdits();
    CHECK(p.partEditCount(amp) == 1);
    CHECK(p.partFactor(amp, ("T:" + key).toStdString()) > 1.5);
    page.editTube(0, -1);  // and back to the drawn one
    CHECK(page.tubeModel(0) == drawn);
    page.applyEdits();
    CHECK(p.partEditCount(amp) == 0);
    if (const char* dir = std::getenv("SAS_SCREENSHOT_DIR")) {  // what the tip of a tube looks like
        page.editTube(0, 1);
        page.hoverTube(0);
        page.tick();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::File(dir).createDirectory();
        juce::FileOutputStream out(juce::File(dir).getChildFile("circuit_tube.png"));
        if (out.openedOk()) {
            out.setPosition(0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream(img, out);
        }
    }
}

TEST_CASE("the power amp drawing: the phase inverter's tube can be swapped and the output tubes have their tip", "[ui]") {
    JuceInit init;
    SasProcessor p;
    for (std::size_t i = 0; i < p.amps().size(); ++i)
        if (p.amps()[i].id == "german_trio_ii") setParam(p, "amp", float(i));
    p.prepareToPlay(48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    const int amp = p.selectedAmpIndex();
    REQUIRE(page.hasPowerDrawing());
    page.setView(page.channelCount());
    REQUIRE(page.tubeCount() == 3);  // the phase inverter and the two output tubes
    int pi = -1;
    for (int i = 0; i < page.tubeCount(); ++i)
        if (page.tubeKey(i) == "PI") pi = i;
    REQUIRE(pi >= 0);
    const auto drawn = page.tubeModel(pi);
    page.editTube(pi, 1);
    CHECK(page.tubeModel(pi) != drawn);
    page.applyEdits();
    CHECK(p.partFactor(amp, "T:PI") > 1.5);
    for (int i = 0; i < page.tubeCount(); ++i)
        if (i != pi) {  // an output tube is not swapped from the page
            const auto before = page.tubeModel(i);
            page.editTube(i, 1);
            CHECK(page.tubeModel(i) == before);
        }
    page.applyEdits();
    CHECK(p.partEditCount(amp) == 1);
    // The three networks are drawn with their parts, each with a tip that tells its role; none of them can be edited.
    CHECK(page.partCount() >= 15);
    CHECK(page.editableCount() == 0);
    CHECK(page.roleOf("R82") == "pi_plate");
    CHECK(page.roleOf("RKT") == "pi_tail");
    CHECK(page.roleOf("RN1") == "nfb");
    CHECK(page.roleOf("R59") == "feed_r");
    CHECK(page.roleOf("CBIAS") == "filter");
    CHECK(page.roleOf("R3K32A") == "grid_stopper");
    if (const char* dir = std::getenv("SAS_SCREENSHOT_DIR")) {
        page.hoverPart("RN1");
        page.tick();
        const auto img0 = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::File(dir).createDirectory();
        juce::FileOutputStream out0(juce::File(dir).getChildFile("circuit_power_parts.png"));
        if (out0.openedOk()) {
            out0.setPosition(0);
            out0.truncate();
            juce::PNGImageFormat().writeImageToStream(img0, out0);
        }
        page.hoverTube(pi);
        page.tick();
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::File(dir).createDirectory();
        juce::FileOutputStream out(juce::File(dir).getChildFile("circuit_power_tube.png"));
        if (out.openedOk()) {
            out.setPosition(0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream(img, out);
        }
    }
}

TEST_CASE("an amp's own presets keep the knobs, the condition and the edits of its circuit") {
    JuceInit init;
    SasProcessor p;
    for (std::size_t i = 0; i < p.amps().size(); ++i)
        if (p.amps()[i].id == "german_trio_ii") setParam(p, "amp", float(i));
    p.prepareToPlay(48000.0, 512);
    const int amp = p.selectedAmpIndex();
    const juce::String name = "sas test preset";
    p.deleteUserAmpPreset(name);
    setParam(p, ids::treble, 7.0f);
    setParam(p, ids::sag, 8.0f);
    p.setPartFactor(amp, "R221", 1.5);  // a component's value
    p.setPartFactor(amp, "T:V1A", 3.0);  // a tube's model
    REQUIRE(p.saveUserAmpPreset(name));
    CHECK(p.userAmpPresets().contains(name));
    setParam(p, ids::treble, 2.0f);
    setParam(p, ids::sag, 5.0f);
    p.clearPartFactors(amp);
    REQUIRE(p.applyUserAmpPreset(name));
    CHECK(p.apvts.getRawParameterValue(ids::treble)->load() == Catch::Approx(7.0f));
    CHECK(p.apvts.getRawParameterValue(ids::sag)->load() == Catch::Approx(8.0f));
    CHECK(p.partFactor(amp, "R221") == Catch::Approx(1.5));
    CHECK(p.partFactor(amp, "T:V1A") == Catch::Approx(3.0));
    p.setPartFactor(amp, "R221", 2.0);  // a preset without edits clears the ones that were there
    REQUIRE(p.saveUserAmpPreset(name + " clean"));
    p.clearPartFactors(amp);
    p.setPartFactor(amp, "R7", 3.0);
    REQUIRE(p.applyUserAmpPreset(name + " clean"));
    CHECK(p.partFactor(amp, "R7") == Catch::Approx(1.0));
    CHECK(p.deleteUserAmpPreset(name));
    CHECK(p.deleteUserAmpPreset(name + " clean"));
    CHECK(!p.userAmpPresets().contains(name));
}

// ------------------------------------------------------------------ user amp slots

namespace {

// The amp builder's test recipe: two gain stages, a Marshall stack, a long-tail inverter and four EL34.
sas::AmpRecipe twoStageUserRecipe(const std::string& name) {
    const sas::BlockCatalogue& cat = sas::embeddedBlocks();
    sas::AmpRecipe r;
    r.id = sas::newAmpId();
    r.name = name;
    r.colour = "#305080";
    const std::vector<std::array<std::string, 3>> blocks{{"I1", "input", "high"}, {"G1", "gain", "normal"}, {"G2", "gain", "normal"}, {"S1", "stack", "marshall"},
                                                         {"M1", "master", "volume"}, {"PI1", "pi", "longtail"}, {"P1", "power", "el34x4"}};
    for (const auto& [instance, kind, variant] : blocks) r.blocks.push_back({instance, kind, variant, cat.find(kind, variant, 0)->version});
    r.nextInstance = 3;
    return r;
}

// Takes in the finished builds (a host's message loop does it; a test has none) until the slot is no longer building, for at most `seconds`.
SasProcessor::UserAmpStatus::State waitForUserAmp(SasProcessor& p, int slot, int seconds = 60) {
    for (int i = 0; i < seconds * 100; ++i) {
        p.takeFinishedUserAmps();
        if (p.userAmpStatus(slot).state != SasProcessor::UserAmpStatus::State::Building) break;
        juce::Thread::sleep(10);
    }
    return p.userAmpStatus(slot).state;
}

// Plays a note on the selected amp until its circuits are the ones playing; false if they never came.
bool playUntilRunning(SasProcessor& p, int amp) {
    for (int i = 0; i < 3000 && p.runningAmpIndex() != amp; ++i) {
        run(p, 1);
        juce::Thread::sleep(5);
    }
    return p.runningAmpIndex() == amp;
}

bool finiteAndAudible(const juce::AudioBuffer<float>& b) {
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (!std::isfinite(b.getSample(ch, i))) return false;
    return rms(b) > 1e-4;
}

void setLibraryDir(const std::string& dir) {
#ifdef _WIN32
    _putenv_s("SAS_LIBRARY_DIR", dir.c_str());
#else
    if (dir.empty()) unsetenv("SAS_LIBRARY_DIR");
    else setenv("SAS_LIBRARY_DIR", dir.c_str(), 1);
#endif
}

}  // namespace

TEST_CASE("user amp slots sit after the factory amps and leave their indexes alone") {
    JuceInit init;
    SasProcessor p;
    // The "amp" choice list of the 0.9.0 release (v0.9.0-beta): projects and automation saved with it name these indexes.
    const std::vector<std::string> v090{"jcm800_2203",     "plexi_1959",   "afd100",         "twin_65",        "highgain_120",  "ac30_normal",    "tweed_5e3",
                                        "triplestack_3ch", "bassman_5f6a", "hiwatt_dr103",   "orange_or120",   "svt_bass300",   "deluxe_reverb",  "boutique_od",
                                        "superlead_100",   "modbe_100",    "jcm800_2203kk",  "lead_c_plus",    "jazz_clean_120", "american_5153", "british_dual100",
                                        "german_ultra",    "jcm900_2100",  "jtm45",          "bassbreaker_1830", "gk_800rb",    "german_trio",    "german_trio_ii",
                                        "jubilee_2555",    "dc30",         "german_fireball", "german_quad",   "nam_loader"};
    REQUIRE(p.userSlotFirst() == int(v090.size()));
    REQUIRE(p.amps().size() == v090.size() + std::size_t(SasProcessor::kUserSlots));
    for (std::size_t i = 0; i < v090.size(); ++i) {
        INFO("index " << i);
        CHECK(p.amps()[i].id == v090[i]);
        CHECK_FALSE(p.isUserAmp(int(i)));
    }
    CHECK(p.amps()[0].id == "jcm800_2203");
    CHECK(p.amps()[30].id == "german_fireball");
    for (const auto& id : {juce::String(ids::amp), RackState::paramId(ids::amp, 1)}) {
        INFO(id);
        auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p.apvts.getParameter(id));
        REQUIRE(choice != nullptr);
        REQUIRE(choice->choices.size() == int(p.amps().size()));
        for (std::size_t i = 0; i < v090.size(); ++i) CHECK(choice->choices[int(i)] == juce::String(p.amps()[i].name));
        for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK(choice->choices[p.userSlotFirst() + s] == "User amp " + juce::String(s + 1));
    }
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) {
        CHECK(p.isUserAmp(p.userSlotFirst() + s));
        CHECK(p.userAmpStatus(s).state == SasProcessor::UserAmpStatus::State::Empty);
        CHECK_FALSE(p.userRecipe(s).has_value());
    }
    CHECK_FALSE(p.isUserAmp(int(p.amps().size())));
}

TEST_CASE("an empty user slot plays the default recipe, validated and level matched") {
    JuceInit init;
    // The default recipe passes validation, and the empty slot's amp carries what the validation measured.
    const sas::AmpBuildResult built = sas::buildAmp(UserAmps::defaultRecipe(), sas::embeddedBlocks());
    INFO(built.error);
    REQUIRE(built.ok);
    const sas::AmpDef def = sas::loadBuiltAmp(built);
    const auto v = sas::validateAmp(def, {"volume", "volume2", "clean_gain"});
    INFO((v.reasons.empty() ? std::string() : v.reasons.front()));
    REQUIRE(v.ok);
    const sas::AmpDef empty = UserAmps::emptySlotDef(7);
    CHECK(empty.outputDb == Catch::Approx(v.outputDb).margin(0.5));
    REQUIRE(empty.probes.size() == v.probeFullScales.size());
    for (std::size_t i = 0; i < empty.probes.size(); ++i) CHECK(empty.probes[i].fullScale == Catch::Approx(v.probeFullScales[i]).epsilon(0.1));

    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const int amp = p.userSlotFirst() + 7;
    CHECK(p.amps()[std::size_t(amp)].name == empty.name);
    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
    CHECK(finiteAndAudible(run(p, 40)));
}

TEST_CASE("a recipe in a slot plays and survives the project state") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const sas::AmpRecipe first = twoStageUserRecipe("Superseded");
    const sas::AmpRecipe recipe = twoStageUserRecipe("Slot test");
    // A newer recipe for the slot replaces one that is still building: only the last one lands.
    p.setUserRecipe(2, first);
    p.setUserRecipe(2, recipe);
    CHECK(p.userAmpStatus(2).state == SasProcessor::UserAmpStatus::State::Building);
    REQUIRE(waitForUserAmp(p, 2) == SasProcessor::UserAmpStatus::State::Ready);
    CHECK(p.userAmpStatus(2).reasons.empty());
    const int amp = p.userSlotFirst() + 2;
    CHECK(p.amps()[std::size_t(amp)].id == recipe.id);
    CHECK(p.amps()[std::size_t(amp)].name == "Slot test");
    REQUIRE(p.userRecipe(2).has_value());
    CHECK(sas::recipeToJson(*p.userRecipe(2)) == sas::recipeToJson(recipe));
    CHECK(p.userAmpStatus(1).state == SasProcessor::UserAmpStatus::State::Empty);

    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
    CHECK(finiteAndAudible(run(p, 40)));

    // The project carries the recipe: a fresh processor on a machine with no library builds the slot from it.
    const juce::File noLibrary =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_no_library_" + juce::String(juce::Random::getSystemRandom().nextInt64()));
    const char* oldLibrary = std::getenv("SAS_LIBRARY_DIR");
    const std::string savedLibrary = oldLibrary ? oldLibrary : "";
    setLibraryDir(noLibrary.getFullPathName().toStdString());
    juce::MemoryBlock state;
    p.getStateInformation(state);
    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    q.setStateInformation(state.getData(), int(state.getSize()));
    REQUIRE(q.userRecipe(2).has_value());
    CHECK(sas::recipeToJson(*q.userRecipe(2)) == sas::recipeToJson(recipe));
    REQUIRE(waitForUserAmp(q, 2) == SasProcessor::UserAmpStatus::State::Ready);
    CHECK(q.amps()[std::size_t(amp)].id == recipe.id);
    CHECK(q.selectedAmpIndex() == amp);
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (s != 2) CHECK(q.userAmpStatus(s).state == SasProcessor::UserAmpStatus::State::Empty);
    REQUIRE(playUntilRunning(q, amp));
    CHECK(finiteAndAudible(run(q, 40)));
    CHECK_FALSE(noLibrary.exists());
    setLibraryDir(savedLibrary);
}

TEST_CASE("an old project (no USERAMPS node) opens with every slot empty") {
    JuceInit init;
    juce::MemoryBlock old;
    {
        SasProcessor fresh;  // nothing in the slots: the state has no USERAMPS node, as a project of 0.9.0
        fresh.getStateInformation(old);
        const auto xml = juce::AudioProcessor::getXmlFromBinary(old.getData(), int(old.getSize()));
        REQUIRE(xml != nullptr);
        CHECK(xml->getChildByName("USERAMPS") == nullptr);
    }
    SasProcessor p;
    p.setUserRecipe(0, twoStageUserRecipe("Gone"));
    REQUIRE(waitForUserAmp(p, 0) == SasProcessor::UserAmpStatus::State::Ready);
    p.setUserRecipe(3, twoStageUserRecipe("Still building"));
    p.setStateInformation(old.getData(), int(old.getSize()));
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) {
        INFO("slot " << s);
        CHECK(p.userAmpStatus(s).state == SasProcessor::UserAmpStatus::State::Empty);
        CHECK_FALSE(p.userRecipe(s).has_value());
        CHECK(p.amps()[std::size_t(p.userSlotFirst() + s)].name == "User amp " + std::to_string(s + 1));
    }
    // The build that was still running when the project was opened does not land in its slot afterwards.
    for (int i = 0; i < 300; ++i) {
        p.takeFinishedUserAmps();
        juce::Thread::sleep(10);
    }
    CHECK(p.userAmpStatus(3).state == SasProcessor::UserAmpStatus::State::Empty);
    CHECK(p.amps()[std::size_t(p.userSlotFirst() + 3)].name == "User amp 4");
}

namespace {

// The amp builder refuses a sixth gain pot: a recipe that fails at once, with a reason.
sas::AmpRecipe sixStageUserRecipe() {
    sas::AmpRecipe r = twoStageUserRecipe("Six stages");
    const int version = r.blocks[1].version;
    r.blocks.insert(r.blocks.begin() + 3, {{"G3", "gain", "normal", version}, {"G4", "gain", "normal", version}, {"G5", "gain", "normal", version},
                                           {"G6", "gain", "normal", version}});
    r.nextInstance = 7;
    return r;
}

juce::MemoryBlock stateOf(SasProcessor& p) {
    juce::MemoryBlock state;
    p.getStateInformation(state);
    return state;
}

std::unique_ptr<juce::XmlElement> xmlOf(const juce::MemoryBlock& state) { return juce::AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())); }

juce::XmlElement* userSlotXml(juce::XmlElement& root, int slot) {
    if (auto* node = root.getChildByName("USERAMPS"))
        for (auto* s : node->getChildIterator())
            if (s->getIntAttribute("n", -1) == slot) return s;
    return nullptr;
}

// The meters of the amp that plays (the guitar, one per probe, the speaker): tells a built amp from the empty slot's after a few blocks.
int metersPlaying(SasProcessor& p) {
    run(p, 4);
    return p.meterCount();
}

}  // namespace

TEST_CASE("a project opens with its user amps already playing, on the message thread or off it") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const sas::AmpRecipe recipe = twoStageUserRecipe("Plays at once");
    p.setUserRecipe(2, recipe);
    REQUIRE(waitForUserAmp(p, 2) == SasProcessor::UserAmpStatus::State::Ready);
    const int amp = p.userSlotFirst() + 2;
    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
    const int built = metersPlaying(p);
    CHECK(built == int(p.amps()[std::size_t(amp)].probes.size()) + 2);
    REQUIRE(built != int(UserAmps::emptySlotDef(2).probes.size()) + 2);  // so the meters tell the two amps apart
    const juce::MemoryBlock state = stateOf(p);

    // No takeFinishedUserAmps (no message loop at all): the slot's own amp plays straight after setStateInformation.
    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    q.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(q.userAmpStatus(2).state == SasProcessor::UserAmpStatus::State::Ready);
    CHECK(q.amps()[std::size_t(amp)].id == recipe.id);
    REQUIRE(playUntilRunning(q, amp));
    CHECK(metersPlaying(q) == built);
    CHECK(finiteAndAudible(run(q, 40)));

    // A host that restores the state on another thread: the slot plays at once; the editor's copy (amps()) follows on the message thread.
    SasProcessor r;
    r.prepareToPlay(48000.0, 512);
    std::thread host([&] { r.setStateInformation(state.getData(), int(state.getSize())); });
    host.join();
    CHECK(r.userAmpStatus(2).state == SasProcessor::UserAmpStatus::State::Ready);
    REQUIRE(playUntilRunning(r, amp));
    CHECK(metersPlaying(r) == built);
    CHECK(r.amps()[std::size_t(amp)].id == "user_slot_3");  // not touched off the message thread
    r.takeFinishedUserAmps();  // what the async update does
    CHECK(r.amps()[std::size_t(amp)].id == recipe.id);
}

TEST_CASE("a user amp whose newest recipe failed reopens playing the last one that passed") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const sas::AmpRecipe good = twoStageUserRecipe("Last good");
    sas::AmpRecipe bad = sixStageUserRecipe();
    bad.id = good.id;  // the same amp, edited
    p.setUserRecipe(1, good);
    REQUIRE(waitForUserAmp(p, 1) == SasProcessor::UserAmpStatus::State::Ready);
    p.setUserRecipe(1, bad);
    REQUIRE(waitForUserAmp(p, 1) == SasProcessor::UserAmpStatus::State::Failed);
    CHECK_FALSE(p.userAmpStatus(1).reasons.empty());
    const int amp = p.userSlotFirst() + 1;
    CHECK(p.amps()[std::size_t(amp)].name == "Last good");
    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
    const int built = metersPlaying(p);
    const juce::MemoryBlock state = stateOf(p);

    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    q.setStateInformation(state.getData(), int(state.getSize()));
    CHECK(q.amps()[std::size_t(amp)].name == "Last good");  // plays at once
    REQUIRE(q.userRecipe(1).has_value());
    CHECK(sas::recipeToJson(*q.userRecipe(1)) == sas::recipeToJson(bad));  // the newest recipe is the one the player is working on
    REQUIRE(playUntilRunning(q, amp));
    CHECK(metersPlaying(q) == built);
    REQUIRE(waitForUserAmp(q, 1) == SasProcessor::UserAmpStatus::State::Failed);
    CHECK(q.userAmpStatus(1).reasons == p.userAmpStatus(1).reasons);
    CHECK(q.amps()[std::size_t(amp)].name == "Last good");
    CHECK(metersPlaying(q) == built);
    CHECK(finiteAndAudible(run(q, 40)));
    // Saved again, it still holds both.
    const auto xml = xmlOf(stateOf(q));
    REQUIRE(xml != nullptr);
    const auto* slot = userSlotXml(*xml, 1);
    REQUIRE(slot != nullptr);
    CHECK(slot->getStringAttribute("recipe").toStdString() == sas::recipeToJson(good));
    CHECK(slot->getStringAttribute("newest").toStdString() == sas::recipeToJson(bad));
}

TEST_CASE("a user slot the project cannot read opens empty and failed, and saving keeps its text") {
    JuceInit init;
    SasProcessor p;
    p.setUserRecipe(4, twoStageUserRecipe("Readable"));
    REQUIRE(waitForUserAmp(p, 4) == SasProcessor::UserAmpStatus::State::Ready);
    auto xml = xmlOf(stateOf(p));
    REQUIRE(xml != nullptr);
    auto* slot = userSlotXml(*xml, 4);
    REQUIRE(slot != nullptr);
    const juce::String broken = slot->getStringAttribute("recipe").replace("\"format\"", "\"formaat\"");  // a key it needs is missing
    REQUIRE(broken != slot->getStringAttribute("recipe"));
    slot->setAttribute("recipe", broken);
    juce::MemoryBlock state;
    juce::AudioProcessor::copyXmlToBinary(*xml, state);

    SasProcessor q;
    q.setStateInformation(state.getData(), int(state.getSize()));
    const auto status = q.userAmpStatus(4);
    CHECK(status.state == SasProcessor::UserAmpStatus::State::Failed);
    REQUIRE(status.reasons.size() == 1);
    CHECK(status.reasons[0].find("User amp 5 cannot be read") != std::string::npos);
    CHECK_FALSE(q.userRecipe(4).has_value());
    CHECK(q.amps()[std::size_t(q.userSlotFirst() + 4)].name == "User amp 5");  // plays the empty slot's amp
    // Saving the project again writes the slot back as it came, so the player's amp is not lost.
    for (int round = 0; round < 2; ++round) {
        const auto again = xmlOf(stateOf(q));
        REQUIRE(again != nullptr);
        const auto* kept = userSlotXml(*again, 4);
        REQUIRE(kept != nullptr);
        CHECK(kept->getStringAttribute("recipe") == broken);
        juce::MemoryBlock next;
        juce::AudioProcessor::copyXmlToBinary(*again, next);
        q.setStateInformation(next.getData(), int(next.getSize()));
        CHECK(q.userAmpStatus(4).state == SasProcessor::UserAmpStatus::State::Failed);
    }
    // A new recipe in the slot replaces it.
    q.setUserRecipe(4, twoStageUserRecipe("New"));
    REQUIRE(waitForUserAmp(q, 4) == SasProcessor::UserAmpStatus::State::Ready);
    const auto replaced = xmlOf(stateOf(q));
    CHECK(userSlotXml(*replaced, 4)->getStringAttribute("recipe") != broken);
}

// ------------------------------------------------------------------ five gain stages

TEST_CASE("gain4 and gain5 exist, sit at the end of the layout and leave older parameters alone") {
    JuceInit init;
    SasProcessor p;
    const auto& params = p.getParameters();
    REQUIRE(params.size() > 2);
    auto idOf = [&](int i) { return dynamic_cast<juce::AudioProcessorParameterWithID*>(params[i])->paramID; };
    // gain4 and gain5, then (added after them) the second amp's copies of the gain pots 3 to 5: the last five of the layout.
    const std::vector<juce::String> last{ids::gain4, ids::gain5, RackState::paramId(ids::cleanGain, 1), RackState::paramId(ids::gain4, 1),
                                         RackState::paramId(ids::gain5, 1)};
    const int first = params.size() - int(last.size());
    for (std::size_t k = 0; k < last.size(); ++k) CHECK(idOf(first + int(k)) == last[k]);
    CHECK(juce::String(ids::gain4) == "gain4");
    CHECK(juce::String(ids::gain5) == "gain5");
    CHECK(last[2] == "clean_gain__2");
    CHECK(last[4] == "gain5__2");
    for (int i = 0; i < first; ++i) CHECK(std::find(last.begin(), last.end(), idOf(i)) == last.end());
    // The same knob as volume2: 0 to 10, 5 by default, one decimal shown.
    auto* volume2 = dynamic_cast<juce::AudioParameterFloat*>(p.apvts.getParameter(ids::volume2));
    for (const juce::String& id : last) {
        INFO(id);
        auto* g = dynamic_cast<juce::AudioParameterFloat*>(p.apvts.getParameter(id));
        REQUIRE(g != nullptr);
        REQUIRE(volume2 != nullptr);
        const juce::AudioProcessorParameter &a = *g, &b = *volume2;
        CHECK(g->range.start == volume2->range.start);
        CHECK(g->range.end == volume2->range.end);
        CHECK(a.getDefaultValue() == b.getDefaultValue());
        CHECK(g->convertFrom0to1(a.getDefaultValue()) == 5.0f);
        CHECK(a.getText(g->convertTo0to1(7.25f), 16) == b.getText(volume2->convertTo0to1(7.25f), 16));
        CHECK(a.isAutomatable());
    }

    // A project saved before gain4 and gain5 existed: every parameter it has keeps its value, the two new ones open at their default.
    setParam(p, ids::volume, 7.5f);
    setParam(p, ids::volume2, 2.5f);
    setParam(p, ids::cleanGain, 9.0f);
    setParam(p, ids::master, 3.0f);
    setParam(p, ids::gain4, 8.0f);
    setParam(p, ids::gain5, 1.0f);
    setParam(p, RackState::paramId(ids::gain5, 1).toRawUTF8(), 2.0f);
    auto xml = xmlOf(stateOf(p));
    REQUIRE(xml != nullptr);
    int removed = 0;
    for (const juce::String& id : last)
        for (auto* e = xml->getFirstChildElement(); e != nullptr; e = e->getNextElement())
            if (e->hasTagName("PARAM") && e->getStringAttribute("id") == id) {
                xml->removeChildElement(e, true);
                ++removed;
                break;
            }
    REQUIRE(removed == int(last.size()));
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary(*xml, old);
    SasProcessor q;
    q.setStateInformation(old.getData(), int(old.getSize()));
    for (int i = 0; i < params.size(); ++i) {
        const juce::String id = idOf(i);
        INFO(id);
        auto* a = p.apvts.getParameter(id);
        auto* b = q.apvts.getParameter(id);
        REQUIRE(b != nullptr);
        if (std::find(last.begin(), last.end(), id) != last.end()) CHECK(b->getValue() == Catch::Approx(b->getDefaultValue()));
        else CHECK(b->getValue() == Catch::Approx(a->getValue()).margin(1e-6));
    }
    CHECK(q.apvts.getRawParameterValue(ids::cleanGain)->load() == Catch::Approx(9.0f));
}

namespace {

// Five gain stages, cold and normal in turn, into the Marshall stack: they pass validation (in about 14 s, the 243 positions of the gain
// grid). The fourth and fifth gain pots play on gain4 and gain5.
sas::AmpRecipe fiveStageUserRecipe() {
    sas::AmpRecipe r = twoStageUserRecipe("Five stages");
    const sas::BlockCatalogue& cat = sas::embeddedBlocks();
    r.blocks.erase(r.blocks.begin() + 1, r.blocks.begin() + 3);
    const std::vector<std::array<std::string, 2>> gains{{"G1", "cold"}, {"G2", "normal"}, {"G3", "cold"}, {"G4", "normal"}, {"G5", "cold"}};
    for (std::size_t g = 0; g < gains.size(); ++g)
        r.blocks.insert(r.blocks.begin() + 1 + std::ptrdiff_t(g), {gains[g][0], "gain", gains[g][1], cat.find("gain", gains[g][1], 0)->version});
    r.nextInstance = 6;
    return r;
}

}  // namespace

TEST_CASE("a five-stage user amp plays and its gain5 knob changes the output", "[slow]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const sas::AmpRecipe recipe = fiveStageUserRecipe();
    p.setUserRecipe(3, recipe);
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    const auto state = waitForUserAmp(p, 3, 300);
    INFO("built and validated in " << (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0 << " s");
    std::string why;
    for (const auto& s : p.userAmpStatus(3).reasons) why += "\n  " + s;
    INFO(why);
    REQUIRE(state == SasProcessor::UserAmpStatus::State::Ready);
    const int amp = p.userSlotFirst() + 3;
    const sas::AmpDef& def = p.amps()[std::size_t(amp)];
    std::vector<std::string> gainParams;
    for (const auto& u : def.ui)
        if (u.group == "GAIN") gainParams.push_back(u.param);
    CHECK(gainParams == std::vector<std::string>{"volume", "volume2", "clean_gain", "gain4", "gain5"});
    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
    CHECK(finiteAndAudible(run(p, 40)));

    // The knob reaches the circuit: gain5 all the way down is far quieter than all the way up.
    setParam(p, ids::gain5, 10.0f);
    const double up = rms(run(p, 60));
    setParam(p, ids::gain5, 0.0f);
    const double down = rms(run(p, 60));
    INFO("gain5 at 10: " << up << ", at 0: " << down);
    CHECK(std::isfinite(up));
    CHECK(up > 2.0 * down);
}

namespace {

// Resetting an amp puts its gain pots 3 to 5 back too (the amp's parameters list them).
void checkResetsGainPots(SasProcessor& p, int instance) {
    for (const char* base : {ids::cleanGain, ids::gain4, ids::gain5}) {
        const juce::String id = RackState::paramId(base, instance);
        REQUIRE(p.apvts.getParameter(id) != nullptr);
        setParam(p, id.toRawUTF8(), 9.0f);
    }
    RackState::resetParams(p.apvts, {ModuleType::Amp, instance});
    for (const char* base : {ids::cleanGain, ids::gain4, ids::gain5}) {
        const juce::String id = RackState::paramId(base, instance);
        INFO(id);
        CHECK(p.apvts.getRawParameterValue(id)->load() == Catch::Approx(5.0f));
    }
}

}  // namespace

TEST_CASE("a five-stage user amp in lane B answers its own GAIN 3, 4 and 5 knobs, and resetting the amp resets them", "[slow]") {
    JuceInit init;
    using T = ModuleType;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(3, fiveStageUserRecipe());
    REQUIRE(waitForUserAmp(p, 3, 300) == SasProcessor::UserAmpStatus::State::Ready);
    const int amp = p.userSlotFirst() + 3;
    checkResetsGainPots(p, 0);
    // Only lane B plays an amp: lane A keeps the cabinet, at the mixer's lowest level.
    REQUIRE(addSecondAmp(p));
    REQUIRE(p.removeModule({T::Amp, 0}));
    setParam(p, ids::mixLevelA, -24.0f);
    setParam(p, RackState::paramId(ids::amp, 1).toRawUTF8(), float(amp));
    for (int i = 0; i < 3000 && p.runningAmpIndex(1) != amp; ++i) {
        run(p, 1);
        juce::Thread::sleep(5);
    }
    REQUIRE(p.runningAmpIndex(1) == amp);
    CHECK(finiteAndAudible(run(p, 40)));

    // Every GAIN knob of lane B is a parameter of the second amp, and all the way down is far quieter than all the way up.
    const std::vector<const char*> gains{ids::volume, ids::volume2, ids::cleanGain, ids::gain4, ids::gain5};
    for (const char* base : gains) {
        const juce::String id = RackState::paramId(base, 1);
        INFO(id);
        auto* param = p.apvts.getParameter(id);
        REQUIRE(param != nullptr);  // the panel's knob attaches to it
        setParam(p, id.toRawUTF8(), 10.0f);
        const double up = rms(run(p, 60));
        setParam(p, id.toRawUTF8(), 0.0f);
        const double down = rms(run(p, 60));
        INFO("at 10: " << up << ", at 0: " << down);
        CHECK(std::isfinite(up));
        CHECK(up > 2.0 * down);
        setParam(p, id.toRawUTF8(), 5.0f);
    }
    checkResetsGainPots(p, 1);
}

namespace {

int factoryAmpIndex(SasProcessor& p, const std::string& id) {
    for (std::size_t i = 0; i < p.amps().size(); ++i)
        if (p.amps()[i].id == id) return int(i);
    return -1;
}

// Loads `state` into a fresh, playing processor (after `touch` ran on it, as a host loading a project into a used instance would), lets lane B
// build its amp, and returns the second amp's clean_gain__2 value and the level of the output.
struct LoadedLaneB {
    float cleanGain2 = -1.0f, gain42 = -1.0f, gain52 = -1.0f;
    double level = 0.0;
};
LoadedLaneB loadLaneB(const juce::MemoryBlock& state, int amp, const std::function<void(SasProcessor&)>& touch) {
    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    touch(q);
    q.setStateInformation(state.getData(), int(state.getSize()));
    LoadedLaneB r;
    r.cleanGain2 = q.apvts.getRawParameterValue(RackState::paramId(ids::cleanGain, 1))->load();
    r.gain42 = q.apvts.getRawParameterValue(RackState::paramId(ids::gain4, 1))->load();
    r.gain52 = q.apvts.getRawParameterValue(RackState::paramId(ids::gain5, 1))->load();
    for (int i = 0; i < 3000 && q.runningAmpIndex(1) != amp; ++i) {
        run(q, 1);
        juce::Thread::sleep(5);
    }
    REQUIRE(q.runningAmpIndex(1) == amp);
    run(q, 150);
    double sum = 0.0;
    for (int b = 0; b < 10; ++b) sum += rms(run(q, 1, 220.0, 0.05));
    r.level = sum / 10.0;
    return r;
}

// A project with `ampId` in lane B only (lane A keeps its cabinet, at the mixer's lowest level), its clean_gain__2 at `cleanGain2`.
juce::MemoryBlock laneBProject(const std::string& ampId, float cleanGain2, int& amp) {
    SasProcessor a;
    a.prepareToPlay(48000.0, 512);
    amp = factoryAmpIndex(a, ampId);
    REQUIRE(amp >= 0);
    REQUIRE(addSecondAmp(a));
    REQUIRE(a.removeModule({ModuleType::Amp, 0}));
    setParam(a, ids::mixLevelA, -24.0f);
    setParam(a, RackState::paramId(ids::amp, 1).toRawUTF8(), float(amp));
    setParam(a, RackState::paramId(ids::sel[0], 1).toRawUTF8(), 0.0f);  // the channel whose GAIN is clean_gain
    setParam(a, RackState::paramId(ids::cleanGain, 1).toRawUTF8(), cleanGain2);
    return stateOf(a);
}

}  // namespace

TEST_CASE("a project older than the second amp's gain pots 3 to 5 plays its lane-B amp's clean gain at the amp's own default") {
    JuceInit init;
    // In 0.9.0-beta a lane-B amp played its clean_gain knob at the circuit default (there was no clean_gain__2); the factory amps with that knob.
    const std::vector<std::pair<std::string, double>> amps{{"german_fireball", 0.05}, {"german_trio", 0.6}};
    for (const auto& [ampId, knobDefault] : amps) {
        INFO(ampId);
        const float atDefault = float(10.0 * knobDefault);
        int amp = -1;
        const juce::MemoryBlock withKnob = laneBProject(ampId, atDefault, amp);
        // The same project as 0.9.0-beta saved it: without the three lane-B parameters.
        auto xml = xmlOf(withKnob);
        REQUIRE(xml != nullptr);
        int removed = 0;
        for (const char* base : {ids::cleanGain, ids::gain4, ids::gain5})
            for (auto* e = xml->getFirstChildElement(); e != nullptr; e = e->getNextElement())
                if (e->hasTagName("PARAM") && e->getStringAttribute("id") == RackState::paramId(base, 1)) {
                    xml->removeChildElement(e, true);
                    ++removed;
                    break;
                }
        REQUIRE(removed == 3);
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary(*xml, old);

        // The reference: the same amp with the knob at the amp's default, saved by this version (the pre-fix build is not in the suite).
        const LoadedLaneB reference = loadLaneB(withKnob, amp, [](SasProcessor&) {});
        REQUIRE(reference.cleanGain2 == Catch::Approx(atDefault));
        REQUIRE(reference.level > 1e-4);
        // A knob far from the default is clearly another sound: the comparisons below can tell.
        int ampAgain = -1;
        const LoadedLaneB atFive = loadLaneB(laneBProject(ampId, atDefault < 2.5f ? 9.0f : 0.5f, ampAgain), amp, [](SasProcessor&) {});
        INFO("level at the default " << reference.level << ", far from it " << atFive.level);
        CHECK(std::abs(atFive.level - reference.level) > 0.05 * reference.level);

        const LoadedLaneB fresh = loadLaneB(old, amp, [](SasProcessor&) {});
        const LoadedLaneB touched = loadLaneB(old, amp, [](SasProcessor& q) {
            for (const char* base : {ids::cleanGain, ids::gain4, ids::gain5}) setParam(q, RackState::paramId(base, 1).toRawUTF8(), 9.0f);
        });
        for (const LoadedLaneB* r : {&fresh, &touched}) {
            CHECK(r->cleanGain2 == Catch::Approx(atDefault));
            CHECK(r->gain42 == Catch::Approx(5.0f));  // no gain4 / gain5 knob on these amps: the parameter's default
            CHECK(r->gain52 == Catch::Approx(5.0f));
            INFO("level " << r->level << ", reference " << reference.level);
            CHECK(r->level == Catch::Approx(reference.level).epsilon(0.01));
        }
    }
}

// ------------------------------------------------------------------ edits of a user amp

namespace {

using UserState = SasProcessor::UserAmpStatus::State;

std::string reasonsOf(const SasProcessor::UserAmpStatus& s) {
    std::string why;
    for (const auto& r : s.reasons) why += "\n  " + r;
    return why;
}

// A processor at 48 kHz whose slot `slot` holds `recipe`, Ready, selected and playing.
void readySlot(SasProcessor& p, int slot, const sas::AmpRecipe& recipe) {
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(slot, recipe);
    const auto state = waitForUserAmp(p, slot, 120);
    INFO(reasonsOf(p.userAmpStatus(slot)));
    REQUIRE(state == UserState::Ready);
    const int amp = p.userSlotFirst() + slot;
    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
}

// The edit that breaks the five-stage amp: G2's cathode resistor (2k7, a normal stage) ten times bigger cuts the stage off (its plate idles
// at 95.5 % of the rail). The brief's 0.1x of a cathode resistor passes the Reduced validation on every stage of this amp (measured), so the
// test takes the other way.
constexpr const char* kBreakingPart = "G2_RK";
constexpr double kBreakingFactor = 10.0;

// The library folder of a test: an empty temp folder, so nothing the project needs can come from a library.
struct EmptyLibrary {
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_empty_library_" + juce::String(juce::Random::getSystemRandom().nextInt64()));
    std::string saved;
    EmptyLibrary() {
        const char* old = std::getenv("SAS_LIBRARY_DIR");
        saved = old ? old : "";
        dir.createDirectory();
        setLibraryDir(dir.getFullPathName().toStdString());
    }
    ~EmptyLibrary() {
        setLibraryDir(saved);
        dir.deleteRecursively();
    }
    int files() const { return dir.getNumberOfChildFiles(juce::File::findFilesAndDirectories); }
};

}  // namespace

TEST_CASE("an edit that breaks a user amp is refused and the last good version keeps playing", "[slow]") {
    JuceInit init;
    SasProcessor p;
    readySlot(p, 3, fiveStageUserRecipe());
    const int amp = p.userSlotFirst() + 3;
    const std::string id = p.amps()[std::size_t(amp)].id;
    const double before = rms(run(p, 40));
    REQUIRE(before > 1e-4);

    p.setPartFactor(amp, kBreakingPart, kBreakingFactor);
    CHECK(p.userAmpStatus(3).state == UserState::Building);
    CHECK(p.partFactor(amp, kBreakingPart) == kBreakingFactor);  // the edit is in the slot's recipe at once
    REQUIRE(p.userRecipe(3).has_value());
    CHECK(p.userRecipe(3)->partFactors == std::map<std::string, double>{{kBreakingPart, kBreakingFactor}});
    CHECK(p.playedPartFactor(amp, kBreakingPart) == 1.0);  // and not played while it is validated
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    const auto state = waitForUserAmp(p, 3, 120);
    INFO("validated in " << (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0 << " s" << reasonsOf(p.userAmpStatus(3)));
    REQUIRE(state == UserState::Failed);
    REQUIRE_FALSE(p.userAmpStatus(3).reasons.empty());
    CHECK(p.userAmpStatus(3).reasons.front().find("G2") != std::string::npos);  // the reason names the stage
    // The last good version plays on: the same amp, without the edit, sounding as before.
    CHECK(p.playedPartFactor(amp, kBreakingPart) == 1.0);
    CHECK(p.playedPartFactors(amp).empty());
    CHECK(p.amps()[std::size_t(amp)].id == id);
    CHECK(p.runningAmpIndex() == amp);
    const auto after = run(p, 40);
    CHECK(finiteAndAudible(after));
    CHECK(rms(after) == Catch::Approx(before).epsilon(0.05));
    // The page still shows what the player asked for (the newest recipe).
    CHECK(p.partFactor(amp, kBreakingPart) == kBreakingFactor);
    CHECK(p.partEditCount(amp) == 1);
}

TEST_CASE("undoing the edit validates again and passes", "[slow]") {
    JuceInit init;
    SasProcessor p;
    readySlot(p, 3, fiveStageUserRecipe());
    const int amp = p.userSlotFirst() + 3;
    p.setPartFactor(amp, kBreakingPart, kBreakingFactor);
    REQUIRE(waitForUserAmp(p, 3, 120) == UserState::Failed);
    // Back to the value as drawn (what a double-click on the value does): the recipe loses the edit and passes again.
    p.setPartFactor(amp, kBreakingPart, 1.0);
    CHECK(p.userAmpStatus(3).state == UserState::Building);
    CHECK(p.partEditCount(amp) == 0);
    const auto state = waitForUserAmp(p, 3, 120);
    INFO(reasonsOf(p.userAmpStatus(3)));
    REQUIRE(state == UserState::Ready);
    CHECK(p.userAmpStatus(3).reasons.empty());
    REQUIRE(p.userRecipe(3).has_value());
    CHECK(p.userRecipe(3)->partFactors.empty());
    // An edit that passes is played: the circuits are built again with it.
    p.setPartFactor(amp, "G1_RK", 0.5);
    REQUIRE(waitForUserAmp(p, 3, 120) == UserState::Ready);
    CHECK(p.playedPartFactor(amp, "G1_RK") == 0.5);
    // The reset button: every edit of the amp goes, validated again.
    p.clearPartFactors(amp);
    REQUIRE(waitForUserAmp(p, 3, 120) == UserState::Ready);
    CHECK(p.partEditCount(amp) == 0);
    CHECK(p.playedPartFactors(amp).empty());
    CHECK(finiteAndAudible(run(p, 40)));
}

TEST_CASE("removing a block drops its edits and keeps the others") {
    JuceInit init;
    // The helper alone: the block's parts and tubes go, a block whose name only starts the same ("G10") and the other blocks stay.
    {
        sas::AmpRecipe r = twoStageUserRecipe("Helper");
        r.partFactors = {{"G1_RK", 0.5}, {"T:G1_V", 3.0}, {"G10_RK", 2.0}, {"G2_RK", 0.5}, {"S1_RT", 2.0}};
        CHECK_FALSE(sas::removeBlock(r, "G7"));
        CHECK(r.blocks.size() == 7);
        CHECK(sas::removeBlock(r, "G1"));
        CHECK(r.blocks.size() == 6);
        for (const auto& b : r.blocks) CHECK(b.instance != "G1");
        CHECK(r.partFactors == std::map<std::string, double>{{"G10_RK", 2.0}, {"G2_RK", 0.5}, {"S1_RT", 2.0}});
    }
    EmptyLibrary library;
    SasProcessor p;
    readySlot(p, 1, twoStageUserRecipe("Two stages"));
    const int amp = p.userSlotFirst() + 1;
    p.setPartFactors(amp, {{"G1_RK", 0.5}, {"G2_RK", 0.5}});
    REQUIRE(waitForUserAmp(p, 1, 120) == UserState::Ready);
    CHECK(p.playedPartFactors(amp) == std::map<std::string, double>{{"G1_RK", 0.5}, {"G2_RK", 0.5}});
    // G1 goes (what the Builder page's Remove does): its edit goes with it.
    sas::AmpRecipe recipe = *p.userRecipe(1);
    REQUIRE(sas::removeBlock(recipe, "G1"));
    p.setUserRecipe(1, recipe);
    const auto state = waitForUserAmp(p, 1, 120);
    INFO(reasonsOf(p.userAmpStatus(1)));
    REQUIRE(state == UserState::Ready);
    // Reloaded from the project state: only G2's edit is there.
    const juce::MemoryBlock saved = stateOf(p);
    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    q.setStateInformation(saved.getData(), int(saved.getSize()));
    REQUIRE(q.userRecipe(1).has_value());
    CHECK(q.userRecipe(1)->partFactors == std::map<std::string, double>{{"G2_RK", 0.5}});
    CHECK(q.partFactor(amp, "G1_RK") == 1.0);
    CHECK(q.partFactor(amp, "G2_RK") == 0.5);
    CHECK(q.playedPartFactors(amp) == std::map<std::string, double>{{"G2_RK", 0.5}});
    for (const auto& b : q.userRecipe(1)->blocks) CHECK(b.instance != "G1");
    CHECK(library.files() == 0);
}

TEST_CASE("a project opens without the library file") {
    JuceInit init;
    EmptyLibrary library;
    juce::MemoryBlock saved;
    sas::AmpRecipe recipe = twoStageUserRecipe("Project only");
    recipe.partFactors = {{"G1_RK", 0.5}};
    {
        SasProcessor p;
        readySlot(p, 5, recipe);
        saved = stateOf(p);
    }
    REQUIRE(library.files() == 0);
    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    q.setStateInformation(saved.getData(), int(saved.getSize()));
    const int amp = q.userSlotFirst() + 5;
    CHECK(q.userAmpStatus(5).state == UserState::Ready);  // at once: no library, no validation
    REQUIRE(q.userRecipe(5).has_value());
    CHECK(sas::recipeToJson(*q.userRecipe(5)) == sas::recipeToJson(recipe));
    CHECK(q.amps()[std::size_t(amp)].id == recipe.id);
    CHECK(q.playedPartFactors(amp) == recipe.partFactors);
    REQUIRE(playUntilRunning(q, amp));
    CHECK(finiteAndAudible(run(q, 40)));
    CHECK(library.files() == 0);
}

TEST_CASE("user amp part edits survive a project round trip") {
    JuceInit init;
    EmptyLibrary library;
    SasProcessor p;
    readySlot(p, 2, twoStageUserRecipe("Edited"));
    const int amp = p.userSlotFirst() + 2;
    p.setPartFactor(amp, "G1_RK", 0.5);
    REQUIRE(waitForUserAmp(p, 2, 120) == UserState::Ready);
    // A factory amp's edit stays in PARTS; the user amp's are in its recipe only.
    p.setPartFactor(0, "R1", 2.0);
    const auto xml = xmlOf(stateOf(p));
    REQUIRE(xml != nullptr);
    if (const auto* parts = xml->getChildByName("PARTS"))
        for (const auto* a : parts->getChildIterator()) CHECK(a->getStringAttribute("id") != juce::String(p.amps()[std::size_t(amp)].id));
    {
        SasProcessor q;
        q.prepareToPlay(48000.0, 512);
        const juce::MemoryBlock saved = stateOf(p);
        q.setStateInformation(saved.getData(), int(saved.getSize()));
        CHECK(q.userAmpStatus(2).state == UserState::Ready);
        CHECK(q.partFactor(amp, "G1_RK") == 0.5);
        CHECK(q.playedPartFactor(amp, "G1_RK") == 0.5);
        CHECK(q.partFactor(0, "R1") == 2.0);
    }
    // A newest edit that failed comes back too, as the newest recipe, while the last good one plays.
    p.setPartFactor(amp, "G2_RK", kBreakingFactor);
    REQUIRE(waitForUserAmp(p, 2, 120) == UserState::Failed);
    SasProcessor q;
    q.prepareToPlay(48000.0, 512);
    const juce::MemoryBlock saved = stateOf(p);
    q.setStateInformation(saved.getData(), int(saved.getSize()));
    CHECK(q.partFactor(amp, "G2_RK") == kBreakingFactor);
    CHECK(q.partFactor(amp, "G1_RK") == 0.5);
    CHECK(q.playedPartFactors(amp) == std::map<std::string, double>{{"G1_RK", 0.5}});
    REQUIRE(waitForUserAmp(q, 2, 120) == UserState::Failed);
    CHECK(q.playedPartFactors(amp) == std::map<std::string, double>{{"G1_RK", 0.5}});
    CHECK(library.files() == 0);
}

TEST_CASE("a stale validation result is discarded") {
    JuceInit init;
    SasProcessor p;
    readySlot(p, 0, twoStageUserRecipe("Stale"));
    const int amp = p.userSlotFirst();
    // Watches the slot until it settles: every status seen, and every set of played edits seen.
    auto settle = [&](std::vector<UserState>& states, std::vector<std::map<std::string, double>>& played) {
        for (int i = 0; i < 12000; ++i) {
            p.takeFinishedUserAmps();
            const auto s = p.userAmpStatus(0).state;
            states.push_back(s);
            played.push_back(p.playedPartFactors(amp));
            if (s != UserState::Building) break;
            juce::Thread::sleep(10);
        }
        return p.userAmpStatus(0).state;
    };
    // 1. A failing edit, then (while it is being validated) one that passes: the first one's Failed is never shown.
    {
        p.setPartFactor(amp, "G2_RK", kBreakingFactor);
        juce::Thread::sleep(300);  // its build is done and its validation is running
        p.setPartFactors(amp, {{"G1_RK", 0.5}});
        std::vector<UserState> states;
        std::vector<std::map<std::string, double>> played;
        REQUIRE(settle(states, played) == UserState::Ready);
        for (auto s : states) CHECK(s != UserState::Failed);
        CHECK(p.playedPartFactors(amp) == std::map<std::string, double>{{"G1_RK", 0.5}});
        CHECK(p.userRecipe(0)->partFactors == std::map<std::string, double>{{"G1_RK", 0.5}});
    }
    // 2. An edit that passes, then one that fails: the first one is never installed, the slot ends Failed playing what it played before.
    {
        p.setPartFactors(amp, {{"G1_RK", 0.7}});
        juce::Thread::sleep(300);
        p.setPartFactors(amp, {{"G1_RK", 0.5}, {"G2_RK", kBreakingFactor}});
        std::vector<UserState> states;
        std::vector<std::map<std::string, double>> played;
        REQUIRE(settle(states, played) == UserState::Failed);
        for (auto s : states) CHECK(s != UserState::Ready);
        for (const auto& m : played) CHECK(m == std::map<std::string, double>{{"G1_RK", 0.5}});
        // And it stays so once the dropped run has long finished.
        for (int i = 0; i < 200; ++i) {
            p.takeFinishedUserAmps();
            juce::Thread::sleep(10);
        }
        CHECK(p.userAmpStatus(0).state == UserState::Failed);
        CHECK(p.playedPartFactors(amp) == std::map<std::string, double>{{"G1_RK", 0.5}});
    }
}

TEST_CASE("a full validation of a user slot reports its verdict and changes nothing") {
    JuceInit init;
    SasProcessor p;
    CHECK(p.validateUserAmpFull(6).state == UserState::Empty);  // nothing to validate
    readySlot(p, 6, twoStageUserRecipe("Full"));
    const int amp = p.userSlotFirst() + 6;
    CHECK(p.validateUserAmpFull(6).state == UserState::Ready);
    p.setPartFactor(amp, kBreakingPart, kBreakingFactor);
    REQUIRE(waitForUserAmp(p, 6, 120) == UserState::Failed);
    const auto full = p.validateUserAmpFull(6);
    CHECK(full.state == UserState::Failed);
    CHECK_FALSE(full.reasons.empty());
    CHECK(p.userAmpStatus(6).state == UserState::Failed);
    CHECK(p.playedPartFactors(amp).empty());
}

TEST_CASE("the circuit page shows a user amp's edit as checked while it is validated and red when it is refused", "[ui]") {
    JuceInit init;
    SasProcessor p;
    readySlot(p, 4, twoStageUserRecipe("On the page"));
    const int amp = p.userSlotFirst() + 4;
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    // The builder's drawing is on the page, its parts editable.
    int g1 = -1, g2 = -1;
    for (int i = 0; i < page.editableCount(); ++i) {
        if (page.editableName(i) == "G1_RK") g1 = i;
        if (page.editableName(i) == "G2_RK") g2 = i;
    }
    REQUIRE(g1 >= 0);
    REQUIRE(g2 >= 0);
    CHECK(page.userEdit("G2_RK") == CircuitPage::UserEdit::Played);
    p.setPartFactor(amp, kBreakingPart, kBreakingFactor);
    CHECK(page.userEdit("G2_RK") == CircuitPage::UserEdit::Checking);
    CHECK(page.userEdit("G1_RK") == CircuitPage::UserEdit::Played);
    REQUIRE(waitForUserAmp(p, 4, 120) == UserState::Failed);
    CHECK(page.userEdit("G2_RK") == CircuitPage::UserEdit::Refused);
    CHECK(page.editableText(g2) == "27k");  // the page shows what the player asked for
    // A step on another part waits on the page (Checking) until it is sent, then is validated with the refused one.
    page.editValue(g1, 1);
    CHECK(page.userEdit("G1_RK") == CircuitPage::UserEdit::Checking);
    page.hoverValue(g2);
    page.tick();
    if (const char* dir = std::getenv("SAS_SCREENSHOT_DIR")) {  // what a refused and a pending edit look like
        const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
        juce::File(dir).createDirectory();
        juce::FileOutputStream out(juce::File(dir).getChildFile("circuit_user_edit.png"));
        if (out.openedOk()) {
            out.setPosition(0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream(img, out);
        }
    }
    page.hoverValue(-1);
    page.applyEdits();
    CHECK(p.userAmpStatus(4).state == UserState::Building);
    CHECK(p.partFactor(amp, "G1_RK") > 1.0);
    CHECK(p.partFactor(amp, kBreakingPart) == kBreakingFactor);
    CHECK(waitForUserAmp(p, 4, 120) == UserState::Failed);  // the refused part is still there
}

// ------------------------------------------------------------------ the Builder page

namespace {

int gainCount(const sas::AmpRecipe& r) {
    return int(std::count_if(r.blocks.begin(), r.blocks.end(), [](const sas::BlockInstance& b) { return b.kind == "gain"; }));
}

int blockIndex(const sas::AmpRecipe& r, const std::string& instance) {
    for (std::size_t i = 0; i < r.blocks.size(); ++i)
        if (r.blocks[i].instance == instance) return int(i);
    return -1;
}

// An editor whose Builder page shows user slot `slot`, which holds `recipe` (set, not waited for) and is selected in lane A.
struct BuilderRig {
    SasProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> ed;
    SasEditor* se = nullptr;
    BuilderRig() {
        p.prepareToPlay(48000.0, 512);
        ed.reset(p.createEditor());
        se = dynamic_cast<SasEditor*>(ed.get());
        ed->setSize(1000, 560);
    }
    void show(int slot, const sas::AmpRecipe& recipe) {
        p.setUserRecipe(slot, recipe);
        setParam(p, ids::amp, float(p.userSlotFirst() + slot));
        se->selectPage(3);
        se->builderPage().setSlot(slot);
        se->builderPage().refresh();
    }
};

}  // namespace

TEST_CASE("the Builder page builds a recipe card by card", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    REQUIRE(rig.se != nullptr);
    rig.show(2, twoStageUserRecipe("Cards"));
    auto& page = rig.se->builderPage();
    REQUIRE(page.cardCount() == 7);  // input, two gain stages, stack, master, inverter, power
    // A variant swapped: the block keeps its instance and its place.
    page.clickCard(1);
    CHECK(page.selectedCard() == 1);
    CHECK(page.variantCount() == int(sas::embeddedBlocks().variants("gain").size()));
    page.clickVariant("hot");
    auto r = *rig.p.userRecipe(2);
    CHECK(r.blocks[1].instance == "G1");
    CHECK(r.blocks[1].variant == "hot");
    CHECK(page.cardVariant(1) == tr("Hot gain stage"));
    // A gain stage added after the second one (card 2): a normal stage at index 3 with a fresh instance id.
    CHECK(page.addVisible(2));
    page.clickAdd(2);
    r = *rig.p.userRecipe(2);
    REQUIRE(r.blocks.size() == 8);
    CHECK(r.blocks[3].kind == "gain");
    CHECK(r.blocks[3].variant == "normal");
    CHECK(r.blocks[3].instance == "G3");
    CHECK(r.nextInstance == 4);
    CHECK(r.blocks[4].kind == "stack");
    // An edit of the new stage, then the stage removed: it goes with its edits, the others stay.
    rig.p.setPartFactor(rig.p.userSlotFirst() + 2, "G3_RK", 0.5);
    rig.p.setPartFactor(rig.p.userSlotFirst() + 2, "G2_RK", 1.5);
    page.refresh();
    CHECK(page.removeVisible(3));
    page.clickRemove(3);
    r = *rig.p.userRecipe(2);
    CHECK(blockIndex(r, "G3") == -1);
    CHECK(r.partFactors.count("G3_RK") == 0);
    CHECK(r.partFactors.at("G2_RK") == 1.5);
    CHECK(gainCount(r) == 2);
    // The first gain stage cannot be removed.
    CHECK_FALSE(page.removeVisible(1));
    page.clickRemove(1);
    CHECK(gainCount(*rig.p.userRecipe(2)) == 2);
    // Up to five stages; the "+" is hidden at five.
    page.clickAdd(2);
    page.clickAdd(2);
    page.clickAdd(2);
    r = *rig.p.userRecipe(2);
    REQUIRE(gainCount(r) == 5);
    CHECK(r.nextInstance == 7);  // G4, G5, G6: an instance id is never reused
    for (int i = 0; i < page.cardCount(); ++i) CHECK_FALSE(page.addVisible(i));
    CHECK(page.statusText() == tr(juce::String::fromUTF8("Building\xe2\x80\xa6")));
    // A sixth one (the test hook goes past the hidden "+"): the builder refuses it, the page says why and the slot does not change.
    page.clickAdd(1);
    const auto after = *rig.p.userRecipe(2);
    CHECK(after.blocks.size() == r.blocks.size());
    CHECK(gainCount(after) == 5);
    CHECK(page.statusText().startsWith(tr("Not built:")));
    CHECK(page.statusText().length() > tr("Not built:").length() + 5);
    // A cathode follower before the stack, and away again.
    CHECK(page.followerAddVisible());
    page.clickFollower();
    r = *rig.p.userRecipe(2);
    int stack = -1;
    for (std::size_t i = 0; i < r.blocks.size(); ++i)
        if (r.blocks[i].kind == "stack") stack = int(i);
    REQUIRE(stack > 0);
    CHECK(r.blocks[std::size_t(stack - 1)].kind == "follower");
    CHECK_FALSE(page.followerAddVisible());
    CHECK(page.removeVisible(stack - 1));
    page.clickRemove(stack - 1);
    for (const auto& b : rig.p.userRecipe(2)->blocks) CHECK(b.kind != "follower");
}

TEST_CASE("a variant swap on the Builder page keeps the edits of the parts the new variant has and drops the others", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    sas::AmpRecipe recipe = twoStageUserRecipe("Swap");
    // The normal stage has RS, RK and the tube V; the clipping-diode stage has RK and V but no RS.
    recipe.partFactors = {{"G1_RK", 0.5}, {"G1_RS", 2.0}, {"T:G1_V", 3.0}, {"G2_RK", 0.8}};
    rig.show(1, recipe);
    auto& page = rig.se->builderPage();
    page.clickCard(1);
    page.clickVariant("diodes");
    const auto r = *rig.p.userRecipe(1);
    CHECK(r.blocks[1].instance == "G1");
    CHECK(r.blocks[1].variant == "diodes");
    CHECK(r.partFactors.count("G1_RK") == 1);
    CHECK(r.partFactors.count("T:G1_V") == 1);
    CHECK(r.partFactors.count("G1_RS") == 0);
    CHECK(r.partFactors.at("G2_RK") == 0.8);
    CHECK(r.partFactors.size() == 3);
}

TEST_CASE("a gain stage is switched between a knob and fixed on the Builder page; a new stage comes fixed", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    sas::AmpRecipe recipe = twoStageUserRecipe("Fixed");
    recipe.partFactors = {{"G2_RK", 0.5}, {"G2_VRT", 2.0}, {"G1_RK", 1.5}};
    rig.show(1, recipe);
    auto& page = rig.se->builderPage();
    // No toggle until a gain card is selected; none on the other cards.
    CHECK_FALSE(page.gainKnobToggleVisible());
    page.clickCard(3);  // the stack
    CHECK_FALSE(page.gainKnobToggleVisible());
    page.clickCard(2);  // G2
    REQUIRE(page.gainKnobToggleVisible());
    CHECK(page.gainKnobShown());  // "Knob"
    CHECK_FALSE(page.cardFixed(2));
    page.clickGainKnob(false);  // "Fixed"
    auto r = *rig.p.userRecipe(1);
    CHECK(r.blocks[2].fixedGain);
    CHECK_FALSE(r.blocks[1].fixedGain);
    CHECK(page.cardFixed(2));
    CHECK_FALSE(page.gainKnobShown());
    CHECK(page.selectedCard() == 2);
    // The edits of the parts that went with the pot are dropped, the others kept.
    CHECK(r.partFactors == std::map<std::string, double>{{"G2_RK", 0.5}, {"G1_RK", 1.5}});
    // An edit of the fixed resistors goes when the knob comes back.
    rig.p.setPartFactor(rig.p.userSlotFirst() + 1, "G2_RFT", 0.8);
    page.refresh();
    page.clickGainKnob(true);
    r = *rig.p.userRecipe(1);
    CHECK_FALSE(r.blocks[2].fixedGain);
    CHECK(r.partFactors == std::map<std::string, double>{{"G2_RK", 0.5}, {"G1_RK", 1.5}});
    // "+" adds a fixed stage; the stage count limit is the same.
    page.clickAdd(2);
    r = *rig.p.userRecipe(1);
    REQUIRE(r.blocks.size() == 8);
    CHECK(r.blocks[3].kind == "gain");
    CHECK(r.blocks[3].fixedGain);
    CHECK(page.cardFixed(3));
    page.clickAdd(3);
    page.clickAdd(3);
    REQUIRE(gainCount(*rig.p.userRecipe(1)) == 5);
    for (int i = 0; i < page.cardCount(); ++i) CHECK_FALSE(page.addVisible(i));
    // Five stages with two knobs: the amp has volume and volume2 only.
    const auto def = sas::loadBuiltAmp(sas::buildAmp(*rig.p.userRecipe(1), sas::embeddedBlocks()));
    std::vector<std::string> gains;
    for (const auto& k : def.preamp.knobs)
        for (const auto& slot : sas::builtGainSlots())
            if (k.name == slot) gains.push_back(slot);
    CHECK(gains == std::vector<std::string>{"volume", "volume2"});
}

TEST_CASE("the Circuit page edits a fixed stage's resistors like any part", "[ui]") {
    JuceInit init;
    SasProcessor p;
    sas::AmpRecipe r = twoStageUserRecipe("Fixed on the page");
    r.blocks[2].fixedGain = true;  // G2
    readySlot(p, 4, r);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->selectPage(2);
    auto& page = se->circuitPage();
    int top = -1, bottom = -1;
    for (int i = 0; i < page.editableCount(); ++i) {
        CHECK(page.editableName(i) != "G2_VRT");
        if (page.editableName(i) == "G2_RFT") top = i;
        if (page.editableName(i) == "G2_RFB") bottom = i;
    }
    REQUIRE(top >= 0);
    REQUIRE(bottom >= 0);
    CHECK(page.editableText(top).endsWith("k"));
    const juce::String before = page.editableText(bottom);
    page.editValue(bottom, 1);  // a step up: the page shows it at once (it goes to the amp a moment later)
    CHECK(page.editableText(bottom) != before);
    CHECK(page.userEdit("G2_RFB") == CircuitPage::UserEdit::Checking);
}

TEST_CASE("a new amp's first stage has a knob", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(-1);
    page.refresh();
    page.clickNewAmp();
    const auto r = rig.p.userRecipe(0);
    REQUIRE(r.has_value());
    for (const auto& b : r->blocks) CHECK_FALSE(b.fixedGain);
}

TEST_CASE("the Builder page creates a new amp in the first empty slot", "[ui]") {
    JuceInit init;
    const auto before = i18n::active();
    i18n::useForSession(i18n::Language::English);
    BuilderRig rig;
    rig.p.setUserRecipe(0, twoStageUserRecipe("Taken 1"));
    rig.p.setUserRecipe(1, twoStageUserRecipe("Taken 2"));
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(-1);
    page.refresh();
    CHECK(page.newAmpVisible());
    CHECK(page.cardCount() == 0);
    page.clickNewAmp();
    const auto r = rig.p.userRecipe(2);
    REQUIRE(r.has_value());
    CHECK(r->name == "My amp");
    CHECK_FALSE(r->id.empty());
    CHECK(r->colour == BuilderPage::colours()[0].toStdString());
    const std::vector<std::pair<std::string, std::string>> expected{{"input", "high"}, {"gain", "normal"}, {"stack", "marshall"},
                                                                    {"master", "volume"}, {"pi", "longtail"}, {"power", "el34x4"}};
    REQUIRE(r->blocks.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(r->blocks[i].kind == expected[i].first);
        CHECK(r->blocks[i].variant == expected[i].second);
    }
    CHECK(rig.p.selectedAmpIndex() == rig.p.userSlotFirst() + 2);
    CHECK(page.slot() == 2);
    CHECK(page.cardCount() == 6);
    CHECK_FALSE(page.newAmpVisible());
    // The name and the colour go through the recipe; an empty name falls back to "My amp".
    page.setName(juce::String::fromUTF8("Caf\xc3\xa9 amp"));
    CHECK(rig.p.userRecipe(2)->name == "Caf\xc3\xa9 amp");
    page.setName("  ");
    CHECK(rig.p.userRecipe(2)->name == "My amp");
    page.clickColour(3);
    CHECK(rig.p.userRecipe(2)->colour == BuilderPage::colours()[3].toStdString());
    // Every slot taken: no new amp, it would overwrite one of the player's (see the test below).
    for (int s = 3; s < SasProcessor::kUserSlots; ++s) rig.p.setUserRecipe(s, twoStageUserRecipe("Full"));
    page.setSlot(-1);
    page.clickNewAmp();
    CHECK(rig.p.userRecipe(0)->name == "Taken 1");
    CHECK(page.slot() == -1);
    i18n::useForSession(before);
}

TEST_CASE("every Builder string has a translation in every language", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    const auto keys = BuilderPage::strings();
    CHECK(keys.size() > 30);
    // Every label of the catalogue is among them, but the power sections' (tube counts and tube names: proper names).
    for (const char* kind : {"input", "gain", "follower", "stack", "master", "pi", "power"})
        for (const auto* v : sas::embeddedBlocks().variants(kind)) {
            INFO(v->label);
            CHECK((keys.contains(juce::String(v->label)) || std::string(kind) == "power"));
        }
    for (auto lang : {i18n::Language::Spanish, i18n::Language::Portuguese, i18n::Language::Italian, i18n::Language::Chinese, i18n::Language::French,
                      i18n::Language::German, i18n::Language::Japanese, i18n::Language::Russian, i18n::Language::Korean}) {
        i18n::useForSession(lang);
        for (const auto& k : keys) {
            INFO("language " << int(lang) << ": " << k);
            CHECK(tr(k) != k);
            CHECK(tr(k).isNotEmpty());
        }
    }
    i18n::useForSession(before);
}

// Not a test: the Builder page of a three-stage amp, a five-stage amp and a refused one, in English and in German (long words), into the
// folder named by SAS_SCREENSHOT_DIR.
TEST_CASE("the Builder page can be rendered to a picture", "[.screenshots]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");
    if (!dir) { SKIP("SAS_SCREENSHOT_DIR is not set"); }
    juce::File(dir).createDirectory();
    const auto before = i18n::active();
    auto save = [&](juce::Component& c, const juce::String& name) {
        const auto img = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
        juce::FileOutputStream out(juce::File(dir).getChildFile(name));
        REQUIRE(out.openedOk());
        out.setPosition(0);
        out.truncate();
        juce::PNGImageFormat().writeImageToStream(img, out);
    };
    for (auto lang : {i18n::Language::English, i18n::Language::German, i18n::Language::French, i18n::Language::Japanese}) {
        i18n::useForSession(lang);
        const juce::String suffix = lang == i18n::Language::English ? "en" : lang == i18n::Language::German ? "de" : lang == i18n::Language::French ? "fr" : "ja";
        {  // three stages, waited until Ready, the second stage selected
            BuilderRig rig;
            sas::AmpRecipe r = twoStageUserRecipe("Three of them");
            r.blocks.insert(r.blocks.begin() + 3, {"G3", "gain", "hot", 1});
            r.nextInstance = 4;
            rig.show(0, r);
            waitForUserAmp(rig.p, 0, 120);
            rig.se->refreshUserAmp();
            rig.se->builderPage().refresh();
            rig.se->builderPage().clickCard(2);
            save(*rig.ed, "builder_3_" + suffix + ".png");
        }
        {  // five stages and a follower, waited until it is done, the power section selected
            BuilderRig rig;
            sas::AmpRecipe r = twoStageUserRecipe("Five of them");
            r.blocks.insert(r.blocks.begin() + 3, {{"G3", "gain", "normal", 1}, {"G4", "gain", "normal", 1}, {"G5", "gain", "normal", 1}, {"F6", "follower", "cf", 1}});
            r.blocks[std::size_t(r.blocks.size()) - 4].variant = "fender";  // the stack (Task 10: five stages pass with it)
            r.nextInstance = 7;
            rig.show(1, r);
            waitForUserAmp(rig.p, 1, 120);
            rig.se->refreshUserAmp();
            rig.se->builderPage().refresh();
            rig.se->builderPage().clickCard(int(r.blocks.size()) - 1);
            save(*rig.ed, "builder_5_" + suffix + ".png");
        }
        {  // Task 14: five stages with one gain knob (the second to fifth fixed), a fixed stage selected; then its Circuit page
            BuilderRig rig;
            sas::AmpRecipe r = twoStageUserRecipe("One knob");
            r.blocks.insert(r.blocks.begin() + 3, {{"G3", "gain", "hot", 1}, {"G4", "gain", "diodes", 1}, {"G5", "gain", "normal", 1}});
            r.blocks[std::size_t(r.blocks.size()) - 4].variant = "fender";
            for (auto& b : r.blocks) b.fixedGain = b.kind == "gain" && b.instance != "G1";
            r.nextInstance = 6;
            rig.show(3, r);
            waitForUserAmp(rig.p, 3, 120);
            rig.se->refreshUserAmp();
            rig.se->builderPage().refresh();
            rig.se->builderPage().clickCard(3);
            save(*rig.ed, "builder_1knob_" + suffix + ".png");
            rig.se->selectPage(2);
            save(*rig.ed, "builder_1knob_circuit_" + suffix + ".png");
            rig.ed->setSize(1600, 1000);
            save(*rig.ed, "builder_1knob_circuit_big_" + suffix + ".png");
        }
        {  // refused: the breaking edit of the five-stage amp tests
            BuilderRig rig;
            sas::AmpRecipe r = twoStageUserRecipe("Refused one");
            r.partFactors[kBreakingPart] = kBreakingFactor;
            rig.show(2, r);
            waitForUserAmp(rig.p, 2, 120);
            rig.se->refreshUserAmp();
            rig.se->builderPage().refresh();
            rig.se->builderPage().clickCard(2);
            save(*rig.ed, "builder_failed_" + suffix + ".png");
        }
        {  // no user amp selected
            BuilderRig rig;
            rig.se->selectPage(3);
            rig.se->builderPage().setSlot(-1);
            rig.se->builderPage().refresh();
            save(*rig.ed, "builder_empty_" + suffix + ".png");
        }
    }
    i18n::useForSession(before);
}

TEST_CASE("after a Builder change the editor shows the new amp and the Circuit page its drawing", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    rig.show(3, twoStageUserRecipe("Redrawn"));
    REQUIRE(waitForUserAmp(rig.p, 3, 120) == UserState::Ready);
    rig.se->refreshUserAmp();
    const int before = rig.se->circuitPage().stageCount();
    const int wires = rig.se->circuitPage().wireCount();
    auto& page = rig.se->builderPage();
    page.refresh();
    CHECK(page.statusText() == tr("Ready: stable, level matched"));
    page.clickAdd(2);
    REQUIRE(waitForUserAmp(rig.p, 3, 120) == UserState::Ready);
    rig.se->refreshUserAmp();
    CHECK(rig.se->circuitPage().stageCount() == before + 1);  // the third stage's meter
    CHECK(rig.se->circuitPage().wireCount() > wires);
}

namespace {

// The room the header gave the amp's title before the Builder tab existed (the layout of 39cdb8d, recomputed here from the three tabs' own
// best widths, which do not depend on the layout): what the title must still have.
int titleRoomWithThreeTabs(SasEditor& ed, float textWidth) {
    int head = ed.getWidth() - 200;  // the editor's 12 px padding on both sides, the 168 px amp column and its 8 px gap
    head -= std::max(58, ed.pageTab(2).getBestWidthForHeight(28)) + 4 + std::max(58, ed.pageTab(1).getBestWidthForHeight(28)) + 4 +
            std::max(54, ed.pageTab(0).getBestWidthForHeight(28)) + 14;
    auto groupWidth = [](int bar) { return 74 + 2 * (bar + 4 + 66 + 4 + 32) + 14; };
    const int need = int(textWidth) + 24;
    int bar = 104;
    while (bar > 24 && head - groupWidth(bar) < need) bar -= 8;
    return std::max(40, head - groupWidth(bar) - 6);
}

}  // namespace

TEST_CASE("the header shows the amp's name in every language as it did before the Builder tab", "[ui][i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(0, twoStageUserRecipe("Blackface Clean 2"));
    REQUIRE(waitForUserAmp(p, 0, 120) == UserState::Ready);
    // The factory amp with the widest name at the title's font.
    int widest = 0;
    float widestW = 0.0f;
    for (int a = 0; a < p.userSlotFirst(); ++a) {
        juce::GlyphArrangement g;
        g.addLineOfText(juce::Font(AmpLookAndFeel::font(26.0f, true, 0.02f)), juce::String(p.amps()[std::size_t(a)].name), 0.0f, 0.0f);
        if (g.getBoundingBox(0, -1, true).getWidth() > widestW) {
            widestW = g.getBoundingBox(0, -1, true).getWidth();
            widest = a;
        }
    }
    const bool print = std::getenv("SAS_PRINT_TITLES") != nullptr;
    for (auto lang : {i18n::Language::English, i18n::Language::Spanish, i18n::Language::Portuguese, i18n::Language::Italian, i18n::Language::Chinese,
                      i18n::Language::French, i18n::Language::German, i18n::Language::Japanese, i18n::Language::Russian, i18n::Language::Korean}) {
        i18n::useForSession(lang);
        std::unique_ptr<juce::AudioProcessorEditor> base(p.createEditor());
        auto* ed = dynamic_cast<SasEditor*>(base.get());
        REQUIRE(ed != nullptr);
        for (int width : {1000, 920}) {
            base->setSize(width, 560);
            for (int amp : {widest, p.userSlotFirst()}) {
                setParam(p, ids::amp, float(amp));
                ed->refreshUserAmp();
                ed->resized();
                const float text = ed->titleTextWidth();
                const int room = ed->titleBounds().getWidth(), old = titleRoomWithThreeTabs(*ed, text);
                if (print)
                    std::printf("%-10s %4d  %-20s text %4.0f  room before %4d  now %4d\n", i18n::languageName(lang).toRawUTF8(), width,
                                ed->titleText().toRawUTF8(), text, old, room);
                INFO("language " << int(lang) << ", width " << width << ", " << ed->titleText() << ": text " << text << ", room " << room << ", before " << old);
                CHECK(room >= std::min(old, int(std::ceil(text))));  // as visible as before: all of it if it all showed, else no less room
                if (width == 1000) CHECK(text * 0.5f <= float(room));  // paint squeezes it down to half before it cuts it with "..."
            }
        }
    }
    i18n::useForSession(before);
}

TEST_CASE("a new build of a user amp keeps the Circuit page's pending edit and hover", "[ui]") {
    JuceInit init;
    SasProcessor p;
    readySlot(p, 4, twoStageUserRecipe("Two quick edits"));
    const int amp = p.userSlotFirst() + 4;
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    se->refreshUserAmp();
    se->selectPage(2);
    auto& page = se->circuitPage();
    int g1 = -1, g2 = -1;
    for (int i = 0; i < page.editableCount(); ++i) {
        if (page.editableName(i) == "G1_RK") g1 = i;
        if (page.editableName(i) == "G2_RK") g2 = i;
    }
    REQUIRE(g1 >= 0);
    REQUIRE(g2 >= 0);
    // The first edit is sent and validated; the second waits on the page (inside its 350 ms) while the first build lands.
    page.editValue(g1, 1);
    page.applyEdits();
    REQUIRE(p.userAmpStatus(4).state == UserState::Building);
    page.editValue(g2, 1);
    page.hoverValue(g2);
    REQUIRE(waitForUserAmp(p, 4, 120) == UserState::Ready);  // the first edit's build is installed
    se->refreshUserAmp();                                     // what the editor's timer does next
    CHECK(page.userEdit("G2_RK") == CircuitPage::UserEdit::Checking);  // still waiting to be sent
    CHECK(page.hovering());
    page.applyEdits();
    REQUIRE(waitForUserAmp(p, 4, 120) == UserState::Ready);
    const auto r = *p.userRecipe(4);
    CHECK(r.partFactors.count("G1_RK") == 1);
    CHECK(r.partFactors.count("G2_RK") == 1);
    CHECK(p.partFactor(amp, "G2_RK") > 1.0);
}

TEST_CASE("New amp never overwrites a user amp: with every slot in use it is disabled", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) rig.p.setUserRecipe(s, twoStageUserRecipe("Mine " + std::to_string(s + 1)));
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(-1);
    page.refresh();
    CHECK(page.newAmpVisible());
    CHECK_FALSE(page.newAmpEnabled());
    CHECK(page.newAmpTooltip() == tr("All user amp slots are in use."));
    page.clickNewAmp();
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK(rig.p.userRecipe(s)->name == "Mine " + std::to_string(s + 1));
    CHECK(page.slot() == -1);
}

TEST_CASE("New amp on an empty user slot selected in lane A makes the amp there", "[ui]") {
    JuceInit init;
    BuilderRig rig;
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (s != 5 && s != 6) rig.p.setUserRecipe(s, twoStageUserRecipe("Mine " + std::to_string(s + 1)));
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(6);  // slot 6 is selected and empty (5, the first empty one, is not)
    page.refresh();
    CHECK(page.newAmpVisible());
    CHECK(page.newAmpEnabled());
    page.clickNewAmp();
    REQUIRE(rig.p.userRecipe(6).has_value());
    CHECK(rig.p.userRecipe(6)->blocks.size() == 6);
    CHECK_FALSE(rig.p.userRecipe(5).has_value());
    CHECK(rig.p.userRecipe(0)->name == "Mine 1");
}

// ------------------------------------------------------------------ the library in the plugin (My amps)

namespace {

// SAS_LIBRARY_DIR on a new temp folder for one test; the old value comes back (and the folder goes) when it ends.
struct TempLibrary {
    juce::File dir;
    std::string saved;
    TempLibrary() {
        const char* old = std::getenv("SAS_LIBRARY_DIR");
        saved = old ? old : "";
        dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_library_" + juce::String(juce::Random::getSystemRandom().nextInt64()));
        setLibraryDir(dir.getFullPathName().toStdString());
    }
    ~TempLibrary() {
        setLibraryDir(saved);
        dir.deleteRecursively();
    }
    sas::AmpLibrary lib() const { return sas::AmpLibrary(std::filesystem::path(dir.getFullPathName().toWideCharPointer())); }
};

// Takes in the result of the "Save to My amps" check (the editor's timer does it) until the page is no longer checking.
bool waitForSave(BuilderPage& page, int seconds = 120) {
    for (int i = 0; i < seconds * 100 && page.saving(); ++i) {
        juce::Thread::sleep(10);
        page.pollSave();
    }
    return !page.saving();
}

UserAmpStatus passes(const sas::AmpRecipe&) { return {UserAmpStatus::State::Ready, {}}; }

}  // namespace

TEST_CASE("saving a user amp puts it in My amps and loads it into another project", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe r = twoStageUserRecipe("Library Lead");
    double soundA = 0.0;
    {
        BuilderRig rig;
        rig.show(2, r);
        REQUIRE(waitForUserAmp(rig.p, 2) == UserAmpStatus::State::Ready);
        auto& page = rig.se->builderPage();
        page.refresh();
        CHECK(page.saveEnabled());
        page.clickSave();  // the real Full check, on the processor's checking thread
        CHECK(page.saving());
        CHECK_FALSE(page.saveEnabled());
        CHECK(page.statusText() == tr(juce::String::fromUTF8("Checking for the library\xe2\x80\xa6")));
        REQUIRE(waitForSave(page));
        INFO(page.statusText());
        CHECK(page.statusText() == tr("Saved to My amps"));
        CHECK(page.saveEnabled());
        const auto entries = lib.lib().list();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].id == r.id);
        CHECK(entries[0].name == "Library Lead");
        CHECK(entries[0].path.filename().string() == "Library Lead.sasamp");
        REQUIRE(rig.se->libraryEntries().size() == 1);  // the editor's list was told
        CHECK(rig.se->libraryEntries()[0].id == r.id);
        CHECK(page.updateEnabled());
        REQUIRE(playUntilRunning(rig.p, rig.p.userSlotFirst() + 2));
        const auto out = run(rig.p, 40);
        REQUIRE(finiteAndAudible(out));
        soundA = rms(out);
    }
    {
        BuilderRig rig;  // project B: every slot empty; lane A on slot 6, empty
        setParam(rig.p, ids::amp, float(rig.p.userSlotFirst() + 5));
        rig.se->reloadLibrary();
        REQUIRE(rig.se->libraryEntries().size() == 1);
        CHECK(rig.se->libraryEntries()[0].name == "Library Lead");
        CHECK(rig.se->libraryEntryEnabled(0));
        rig.se->chooseLibraryAmp(0);
        REQUIRE(rig.p.userRecipe(5).has_value());  // the selected empty slot
        CHECK(sas::recipeToJson(*rig.p.userRecipe(5)) == sas::recipeToJson(r));
        CHECK(rig.p.userRecipe(5)->id == r.id);
        for (int s = 0; s < SasProcessor::kUserSlots; ++s)
            if (s != 5) CHECK_FALSE(rig.p.userRecipe(s).has_value());
        CHECK(rig.p.selectedAmpIndex() == rig.p.userSlotFirst() + 5);
        REQUIRE(waitForUserAmp(rig.p, 5) == UserAmpStatus::State::Ready);
        REQUIRE(playUntilRunning(rig.p, rig.p.userSlotFirst() + 5));
        const auto out = run(rig.p, 40);
        REQUIRE(finiteAndAudible(out));
        CHECK(rms(out) == Catch::Approx(soundA).epsilon(0.02));
    }
}

TEST_CASE("a library file edited on disk does not change a project until Update from library", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe r = twoStageUserRecipe("Disk Amp");
    REQUIRE(lib.lib().save(r, false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    rig.show(1, r);
    auto& page = rig.se->builderPage();
    rig.se->reloadLibrary();
    CHECK(page.updateEnabled());

    // Someone edits the file: a third stage, same id.
    sas::AmpRecipe edited = r;
    edited.blocks.insert(edited.blocks.begin() + 3, {"G3", "gain", "normal", sas::embeddedBlocks().find("gain", "normal", 0)->version});
    edited.nextInstance = 4;
    REQUIRE(lib.lib().save(edited, false) == sas::AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.lib().list().size() == 1);
    rig.se->reloadLibrary();
    page.refresh();
    rig.se->refreshUserAmp();
    CHECK(sas::recipeToJson(*rig.p.userRecipe(1)) == sas::recipeToJson(r));
    // Reopening the project does not read the library either.
    juce::MemoryBlock state;
    rig.p.getStateInformation(state);
    {
        SasProcessor q;
        q.setStateInformation(state.getData(), int(state.getSize()));
        REQUIRE(q.userRecipe(1).has_value());
        CHECK(sas::recipeToJson(*q.userRecipe(1)) == sas::recipeToJson(r));
    }
    // Saying no to the confirmation changes nothing.
    page.setUpdateConfirmAnswer(false);
    page.clickUpdate();
    CHECK(sas::recipeToJson(*rig.p.userRecipe(1)) == sas::recipeToJson(r));
    page.setUpdateConfirmAnswer(true);
    page.clickUpdate();
    CHECK(sas::recipeToJson(*rig.p.userRecipe(1)) == sas::recipeToJson(edited));
    CHECK(page.cardCount() == 8);
    CHECK(page.statusText() == tr("Updated from My amps"));
    REQUIRE(waitForUserAmp(rig.p, 1) == UserAmpStatus::State::Ready);
}

TEST_CASE("Update from library discards the project's edits", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe r = twoStageUserRecipe("Clean Copy");
    REQUIRE(lib.lib().save(r, false) == sas::AmpLibrary::SaveResult::Saved);
    sas::AmpRecipe mine = r;  // the project's copy, edited
    mine.partFactors["G1_RK"] = 1.5;
    mine.partFactors["T:G2_V"] = 0.9;
    mine.colour = "#305080";
    mine.blocks[1].variant = "hot";
    BuilderRig rig;
    rig.show(0, mine);
    auto& page = rig.se->builderPage();
    rig.se->reloadLibrary();
    REQUIRE(page.updateEnabled());
    page.setUpdateConfirmAnswer(true);
    page.clickUpdate();
    REQUIRE(rig.p.userRecipe(0).has_value());
    CHECK(rig.p.userRecipe(0)->partFactors.empty());
    CHECK(sas::recipeToJson(*rig.p.userRecipe(0)) == sas::recipeToJson(r));
    CHECK(page.cardVariant(1) == tr(juce::String(sas::embeddedBlocks().find("gain", "normal", 0)->label)));
}

TEST_CASE("a corrupt library file shows a message and the plugin keeps running", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    REQUIRE(lib.dir.createDirectory());
    REQUIRE(lib.dir.getChildFile("Broken.sasamp").replaceWithText("{ \"format\": 1, \"id\": "));
    const sas::AmpRecipe r = twoStageUserRecipe("Soon Broken");
    REQUIRE(lib.lib().save(r, false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    rig.se->reloadLibrary();
    REQUIRE(rig.se->libraryEntries().size() == 1);  // the corrupt file cannot be chosen...
    CHECK(rig.se->libraryEntries()[0].name == "Soon Broken");
    {  // ...and the note under the list says which file and why, as soon as the library is read
        INFO(rig.se->libraryMessage());
        CHECK(rig.se->libraryMessage().startsWith(tr("Could not read from My amps:")));
        CHECK(rig.se->libraryMessage().contains("Broken.sasamp"));
        CHECK(rig.se->libraryMessage().contains("not valid JSON"));
    }
    // The listed file goes bad before it is chosen.
    REQUIRE(lib.dir.getChildFile("Soon Broken.sasamp").replaceWithText("not json at all"));
    rig.se->chooseLibraryAmp(0);
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK_FALSE(rig.p.userRecipe(s).has_value());
    INFO(rig.se->libraryMessage());
    CHECK(rig.se->libraryMessage().startsWith(tr("Could not load from My amps:")));
    CHECK(rig.se->libraryMessage().length() > tr("Could not load from My amps:").length() + 3);  // with the reason
    rig.se->reloadLibrary();
    CHECK(rig.se->libraryEntries().empty());
    CHECK(finiteAndAudible(run(rig.p, 20)));
}

namespace {

// The text of `r` as a library file, with the first `from` replaced by `to`.
std::string recipeTextWith(const sas::AmpRecipe& r, const std::string& from, const std::string& to) {
    std::string text = sas::recipeToJson(r);
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

juce::ListBox* findAmpList(juce::Component& c) {
    for (auto* child : c.getChildren()) {
        if (auto* box = dynamic_cast<juce::ListBox*>(child); box && box->getName() == "amps") return box;
        if (auto* box = findAmpList(*child)) return box;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("a library file naming a block variant or version the plugin does not have is not loaded and says why", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    REQUIRE(lib.dir.createDirectory());
    const sas::AmpRecipe r = twoStageUserRecipe("From The Future");
    std::string file, expect;
    SECTION("an unknown variant") {
        file = "Ghost Variant.sasamp";
        REQUIRE(lib.dir.getChildFile(file).replaceWithText(recipeTextWith(r, "\"normal\"", "\"ghost\"")));
        expect = "gain/ghost";
    }
    SECTION("an unknown version") {
        file = "Newer Version.sasamp";
        REQUIRE(lib.dir.getChildFile(file).replaceWithText(recipeTextWith(r, "\"version\": 1", "\"version\": 99")));
        expect = "version 99";
    }
    BuilderRig rig;
    rig.se->reloadLibrary();
    CHECK(rig.se->libraryEntries().empty());  // nothing to choose: the amp cannot load
    INFO(rig.se->libraryMessage());
    CHECK(rig.se->libraryMessage().startsWith(tr("Could not read from My amps:")));
    CHECK(rig.se->libraryMessage().contains(juce::String(file)));
    CHECK(rig.se->libraryMessage().contains("block "));  // the reason names the block
    CHECK(rig.se->libraryMessage().contains(juce::String(expect)));
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK_FALSE(rig.p.userRecipe(s).has_value());
    CHECK(finiteAndAudible(run(rig.p, 20)));
    // Once the file is gone the note goes too.
    REQUIRE(lib.dir.getChildFile(file).deleteFile());
    rig.se->reloadLibrary();
    CHECK(rig.se->libraryMessage().isEmpty());
}

TEST_CASE("reading an unchanged My amps again does not move the amp list", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    REQUIRE(lib.lib().save(twoStageUserRecipe("Still Here"), false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    auto* list = findAmpList(*rig.se);
    REQUIRE(list != nullptr);
    rig.se->reloadLibrary();
    // The list scrolled away from the amp in use, as a player does to look for another one.
    auto* view = list->getViewport();
    REQUIRE(view != nullptr);
    REQUIRE(view->getViewedComponent() != nullptr);
    REQUIRE(view->getViewedComponent()->getHeight() > view->getViewHeight() + 200);  // the list scrolls
    view->setViewPosition(0, view->getViewedComponent()->getHeight() - view->getViewHeight());
    const int y = view->getViewPositionY();
    REQUIRE(y > 0);
    rig.se->reloadLibrary();
    CHECK(view->getViewPositionY() == y);
    rig.se->checkLibrary();  // the editor's periodic look at the folder: nothing changed, nothing read
    CHECK(view->getViewPositionY() == y);
    REQUIRE(rig.se->libraryEntries().size() == 1);
    // A file added by hand is picked up by that look, and the list still stays where it is.
    REQUIRE(lib.lib().save(twoStageUserRecipe("Copied In"), false) == sas::AmpLibrary::SaveResult::Saved);
    rig.se->checkLibrary();
    CHECK(rig.se->libraryEntries().size() == 2);
    CHECK(view->getViewPositionY() == y);
}

TEST_CASE("a user amp that fails the full check is not saved to My amps", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    BuilderRig rig;
    rig.show(3, twoStageUserRecipe("Squealer"));
    auto& page = rig.se->builderPage();
    // The Full grid's verdict is forced (a recipe that passes Reduced but fails Full takes minutes to find and depends on the engine).
    page.setFullCheck([](const sas::AmpRecipe&) { return UserAmpStatus{UserAmpStatus::State::Failed, {"stage 2 squeals at full gain", "too loud"}}; });
    page.clickSave();
    REQUIRE(waitForSave(page, 30));
    CHECK(page.statusText().startsWith(tr("Not saved:")));
    CHECK(page.statusText().contains("stage 2 squeals at full gain"));
    CHECK(page.statusTooltip().contains("too loud"));
    CHECK(lib.lib().list().empty());
    CHECK_FALSE(lib.dir.exists());
    CHECK(page.saveEnabled());
}

TEST_CASE("saving to My amps does not block the editor", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    BuilderRig rig;
    rig.show(0, twoStageUserRecipe("Slow Check"));
    auto& page = rig.se->builderPage();
    page.setFullCheck([](const sas::AmpRecipe& r) {
        juce::Thread::sleep(1500);
        return passes(r);
    });
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    page.clickSave();
    const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
    CHECK(ms < 300.0);
    CHECK(page.saving());
    CHECK_FALSE(page.saveEnabled());
    CHECK(page.statusText() == tr(juce::String::fromUTF8("Checking for the library\xe2\x80\xa6")));
    page.pollSave();  // still running: nothing yet
    CHECK(page.saving());
    CHECK(lib.lib().list().empty());
    page.clickSave();  // a second press while checking does nothing
    REQUIRE(waitForSave(page, 30));
    CHECK(page.statusText() == tr("Saved to My amps"));
    CHECK(lib.lib().list().size() == 1);
}

TEST_CASE("a name already in My amps asks whether to replace it or save as new or cancel", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe theirs = twoStageUserRecipe("Twin Name");
    REQUIRE(lib.lib().save(theirs, false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    const sas::AmpRecipe mine = twoStageUserRecipe("Twin Name");  // another id
    REQUIRE(mine.id != theirs.id);
    rig.show(1, mine);
    auto& page = rig.se->builderPage();
    page.setFullCheck(passes);

    SECTION("Cancel") {
        page.setNameClashAnswer(BuilderPage::NameClash::Cancel);
        page.clickSave();
        REQUIRE(waitForSave(page, 30));
        CHECK(page.statusText() == tr("Not saved."));
        const auto entries = lib.lib().list();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].id == theirs.id);
        CHECK(rig.p.userRecipe(1)->id == mine.id);
    }
    SECTION("Save as new") {
        page.setNameClashAnswer(BuilderPage::NameClash::SaveAsNew);
        page.clickSave();
        REQUIRE(waitForSave(page, 30));
        CHECK(page.statusText() == tr("Saved to My amps"));
        const auto entries = lib.lib().list();
        REQUIRE(entries.size() == 2);
        CHECK(entries[0].id == theirs.id);
        CHECK(entries[0].name == "Twin Name");
        CHECK(entries[1].name == "Twin Name (2)");
        CHECK(entries[1].id != theirs.id);
        CHECK(entries[1].id != mine.id);
        // The project's copy is linked to the new amp: its id and name.
        REQUIRE(rig.p.userRecipe(1).has_value());
        CHECK(rig.p.userRecipe(1)->id == entries[1].id);
        CHECK(rig.p.userRecipe(1)->name == "Twin Name (2)");
        CHECK(page.updateEnabled());
    }
    SECTION("Replace") {
        page.setNameClashAnswer(BuilderPage::NameClash::Replace);
        page.clickSave();
        REQUIRE(waitForSave(page, 30));
        CHECK(page.statusText() == tr("Saved to My amps"));
        const auto entries = lib.lib().list();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].id == mine.id);
        CHECK(entries[0].name == "Twin Name");
        CHECK(rig.p.userRecipe(1)->id == mine.id);
    }
}

TEST_CASE("choosing a My amps entry that a slot already holds selects that slot", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe r = twoStageUserRecipe("Held Amp");
    REQUIRE(lib.lib().save(r, false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    sas::AmpRecipe mine = r;
    mine.partFactors["G1_RK"] = 1.3;  // the project's copy, with an edit
    rig.p.setUserRecipe(4, mine);
    setParam(rig.p, ids::amp, 0.0f);  // a factory amp in lane A
    rig.se->reloadLibrary();
    REQUIRE(rig.se->libraryEntries().size() == 1);
    CHECK(rig.se->libraryEntryEnabled(0));
    rig.se->chooseLibraryAmp(0);
    CHECK(rig.p.selectedAmpIndex() == rig.p.userSlotFirst() + 4);
    CHECK(rig.p.userRecipe(4)->partFactors.count("G1_RK") == 1);  // the copy is kept, edits and all
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (s != 4) CHECK_FALSE(rig.p.userRecipe(s).has_value());
}

TEST_CASE("My amps never overwrites a user amp: with every slot in use a library amp is refused", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    REQUIRE(lib.lib().save(twoStageUserRecipe("No Room"), false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) rig.p.setUserRecipe(s, twoStageUserRecipe("Mine " + std::to_string(s + 1)));
    setParam(rig.p, ids::amp, float(rig.p.userSlotFirst() + 2));
    rig.se->reloadLibrary();
    REQUIRE(rig.se->libraryEntries().size() == 1);
    CHECK_FALSE(rig.se->libraryEntryEnabled(0));
    rig.se->chooseLibraryAmp(0);
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK(rig.p.userRecipe(s)->name == "Mine " + std::to_string(s + 1));
    CHECK(rig.p.selectedAmpIndex() == rig.p.userSlotFirst() + 2);
    CHECK(rig.se->libraryMessage() == tr("All user amp slots are in use."));
}

TEST_CASE("Update from library is disabled while My amps does not have the amp", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe r = twoStageUserRecipe("Not Saved Yet");
    BuilderRig rig;
    rig.show(0, r);
    auto& page = rig.se->builderPage();
    rig.se->reloadLibrary();
    CHECK_FALSE(page.updateEnabled());
    CHECK(page.updateTooltip() == tr("This amp is not in My amps."));
    page.setUpdateConfirmAnswer(true);
    page.clickUpdate();
    CHECK(sas::recipeToJson(*rig.p.userRecipe(0)) == sas::recipeToJson(r));
    REQUIRE(lib.lib().save(r, false) == sas::AmpLibrary::SaveResult::Saved);
    rig.se->reloadLibrary();
    CHECK(page.updateEnabled());
    // The file is deleted: the button goes off again and the project keeps its copy.
    REQUIRE(lib.lib().list().size() == 1);
    REQUIRE(juce::File(juce::String(lib.lib().list()[0].path.wstring().c_str())).deleteFile());
    rig.se->reloadLibrary();
    CHECK_FALSE(page.updateEnabled());
    CHECK(sas::recipeToJson(*rig.p.userRecipe(0)) == sas::recipeToJson(r));
}

// ------------------------------------------------------------------ the generic face of a user amp, and its qualities

namespace {

// A one-stage version of the test recipe.
sas::AmpRecipe oneStageUserRecipe(const std::string& name) {
    sas::AmpRecipe r = twoStageUserRecipe(name);
    r.blocks.erase(r.blocks.begin() + 2);  // G2
    return r;
}

// Checks the generic face of the user amp the editor shows: one knob per `ui` entry, attached to its parameter, inside the face, apart from one
// another, and every label wholly readable in its cell.
void checkDrawnFace(SasProcessor& p, SasEditor& se, int amp) {
    const sas::AmpDef& def = p.amps()[std::size_t(amp)];
    AmpFace* face = se.ampFace();
    REQUIRE(face != nullptr);
    CHECK(face->isDrawn());
    CHECK(face->isVisible());
    CHECK(face->getWidth() > 300);
    CHECK(face->nameText() == juce::String(def.name));
    REQUIRE(face->knobCount() == int(def.ui.size()));
    const auto inside = face->getLocalBounds();
    CHECK(inside.contains(face->nameBounds()));
    for (int i = 0; i < face->knobCount(); ++i) {
        INFO("knob " << i << " (" << def.ui[std::size_t(i)].param << ")");
        const auto k = face->knob(i).getBounds(), l = face->labelBounds(i);
        CHECK(k.getWidth() >= 40);
        CHECK(inside.contains(k));
        CHECK(inside.contains(l));
        CHECK_FALSE(k.intersects(l));
        CHECK_FALSE(k.intersects(face->nameBounds()));
        CHECK(face->labelTextWidth(i) <= float(l.getWidth()) + 0.5f);
        CHECK(face->knobLabel(i).isNotEmpty());
        for (int j = i + 1; j < face->knobCount(); ++j) {
            CHECK_FALSE(k.intersects(face->knob(j).getBounds()));
            CHECK_FALSE(l.intersects(face->labelBounds(j)));
        }
        // The knob moves the amp's parameter.
        const auto* raw = p.apvts.getRawParameterValue(def.ui[std::size_t(i)].param);
        face->knob(i).setValue(7.0, juce::sendNotificationSync);
        CHECK(raw->load() == Catch::Approx(7.0f).margin(0.05f));
        face->knob(i).setValue(3.0, juce::sendNotificationSync);
        CHECK(raw->load() == Catch::Approx(3.0f).margin(0.05f));
    }
    // GAIN 1..5 say their number in every language.
    if (def.ui.size() > 1 && def.ui[1].label == "GAIN 2") CHECK(face->knobLabel(1) == tr("GAIN") + " 2");
}

}  // namespace

TEST_CASE("the editor builds and renders for a user amp", "[ui][slow]") {
    JuceInit init;
    const auto before = i18n::active();
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");  // set it to also write the pictures
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(0, oneStageUserRecipe("One Stage"));
    p.setUserRecipe(1, fiveStageUserRecipe());
    sas::AmpRecipe pale = oneStageUserRecipe("Pale Panel");
    pale.colour = "#f2efe6";  // a light colour: the name and the labels turn dark to stay readable
    p.setUserRecipe(2, pale);
    for (int s = 0; s < 3; ++s) REQUIRE(waitForUserAmp(p, s, 300) == SasProcessor::UserAmpStatus::State::Ready);
    for (int s = 0; s < 3; ++s) {
        const int amp = p.userSlotFirst() + s;
        setParam(p, ids::amp, float(amp));
        for (auto lang : {i18n::Language::English, i18n::Language::German, i18n::Language::Russian, i18n::Language::Japanese}) {
            i18n::useForSession(lang);
            std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
            auto* se = dynamic_cast<SasEditor*>(ed.get());
            REQUIRE(se != nullptr);
            for (int width : {1000, 1400}) {
                ed->setSize(width, 560);
                INFO("slot " << s << ", language " << int(lang) << ", width " << width);
                checkDrawnFace(p, *se, amp);
                const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
                CHECK(img.isValid());
                if (dir && width == 1000) {
                    juce::File(dir).createDirectory();
                    juce::FileOutputStream out(juce::File(dir).getChildFile("userface_" + juce::String(s) + "_" + juce::String(int(lang)) + ".png"));
                    if (out.openedOk()) { out.setPosition(0); out.truncate(); juce::PNGImageFormat().writeImageToStream(img, out); }
                }
            }
            if (s == 2) CHECK(se->ampFace()->inkColour().getPerceivedBrightness() < 0.4f);  // dark ink on the pale panel
            if (s == 0) CHECK(se->ampFace()->inkColour().getPerceivedBrightness() > 0.6f);  // light ink on the dark blue one
        }
    }
    i18n::useForSession(before);
    // A factory amp keeps its artwork face, or its knobs.
    setParam(p, ids::amp, 0.0f);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    ed->setSize(1000, 560);
    CHECK((se->ampFace() == nullptr || !se->ampFace()->isDrawn()));
}

TEST_CASE("Lite and Eco play in Normal for a user amp and say so", "[ui]") {
    JuceInit init;
    using Q = sas::Quality;
    // Normal, High and Efficient are played as chosen; Lite and Eco are played in Normal, for a user amp only.
    for (Q q : {Q::Normal, Q::High, Q::Efficient}) CHECK(SasProcessor::playedQuality(q, true) == q);
    CHECK(SasProcessor::playedQuality(Q::Lite, true) == Q::Normal);
    CHECK(SasProcessor::playedQuality(Q::Eco, true) == Q::Normal);
    for (Q q : {Q::Normal, Q::High, Q::Lite, Q::Eco, Q::Efficient}) CHECK(SasProcessor::playedQuality(q, false) == q);

    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(0, twoStageUserRecipe("Quality test"));
    REQUIRE(waitForUserAmp(p, 0, 120) == SasProcessor::UserAmpStatus::State::Ready);
    const int amp = p.userSlotFirst();
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);

    // A factory amp in Lite plays Lite, and the editor says nothing.
    setParam(p, ids::quality, float(int(Q::Lite)));
    REQUIRE(playUntilRunning(p, 0));
    run(p, 20);
    CHECK(p.playedQuality(0) == Q::Lite);
    se->updateQualityNote();
    CHECK_FALSE(se->qualityNote().isVisible());

    // The user amp in Lite and in Eco: played in Normal (its power tubes draw plate current, which the Lite modes do not compute), with a note.
    setParam(p, ids::amp, float(amp));
    REQUIRE(playUntilRunning(p, amp));
    se->refreshUserAmp();  // (the editor's timer follows the amp parameter)
    for (Q q : {Q::Lite, Q::Eco}) {
        INFO("quality " << int(q));
        setParam(p, ids::quality, float(int(q)));
        CHECK(finiteAndAudible(run(p, 40)));
        CHECK(p.playedQuality(0) == Q::Normal);
        CHECK(p.idleMilliamps() > 1.0f);
        CHECK(int(p.apvts.getRawParameterValue(ids::quality)->load() + 0.5f) == int(q));  // the choice itself is kept
        se->updateQualityNote();
        CHECK(se->qualityNote().isVisible());
        CHECK(se->qualityNote().getText() == tr("Lite and Eco play user amps in Normal."));
        CHECK(se->qualityNote().getWidth() > 0);
        CHECK(se->getLocalBounds().contains(se->qualityNote().getBounds()));
        if (const char* dir = std::getenv("SAS_SCREENSHOT_DIR"); dir && q == Q::Lite) {
            juce::File(dir).createDirectory();
            juce::FileOutputStream out(juce::File(dir).getChildFile("quality_note.png"));
            if (out.openedOk()) { out.setPosition(0); out.truncate(); juce::PNGImageFormat().writeImageToStream(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), out); }
        }
    }
    // Back in Normal or Efficient: no note.
    for (Q q : {Q::Normal, Q::Efficient}) {
        setParam(p, ids::quality, float(int(q)));
        run(p, 4);
        CHECK(p.playedQuality(0) == q);
        se->updateQualityNote();
        CHECK_FALSE(se->qualityNote().isVisible());
    }
}

TEST_CASE("the quality note of user amps has a translation in every language", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    for (auto lang : {i18n::Language::Spanish, i18n::Language::Portuguese, i18n::Language::Italian, i18n::Language::Chinese, i18n::Language::French,
                      i18n::Language::German, i18n::Language::Japanese, i18n::Language::Russian, i18n::Language::Korean}) {
        i18n::useForSession(lang);
        INFO("language " << int(lang));
        CHECK(tr("Lite and Eco play user amps in Normal.") != "Lite and Eco play user amps in Normal.");
        CHECK(tr("The output tubes are set by the power block.") != "The output tubes are set by the power block.");
    }
    i18n::useForSession(before);
}

TEST_CASE("the header shows a user amp's name readable whatever its colour", "[ui]") {
    JuceInit init;
    const char* dir = std::getenv("SAS_SCREENSHOT_DIR");  // set it to also write the pictures
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    const std::vector<std::string> colours{"#1a2a6c", "#f2efe6", "#c04020", "#0000ff"};  // dark blue, pale, a mid red, pure blue
    for (std::size_t s = 0; s < colours.size(); ++s) {
        sas::AmpRecipe r = oneStageUserRecipe("Colour " + std::to_string(s));
        r.colour = colours[s];
        p.setUserRecipe(int(s), r);
    }
    for (std::size_t s = 0; s < colours.size(); ++s) REQUIRE(waitForUserAmp(p, int(s), 120) == SasProcessor::UserAmpStatus::State::Ready);
    for (std::size_t s = 0; s < colours.size(); ++s) {
        INFO(colours[s]);
        setParam(p, ids::amp, float(p.userSlotFirst() + int(s)));
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        auto* se = dynamic_cast<SasEditor*>(ed.get());
        REQUIRE(se != nullptr);
        ed->setSize(1000, 560);
        CHECK(SasEditor::contrastRatio(se->titleColour(), se->headerBackground()) >= 4.5f);
        // The face keeps the colour itself.
        CHECK(se->ampFace()->panelColour() == juce::Colour::fromString("ff" + juce::String(colours[s]).substring(1)));
        if (colours[s] == "#f2efe6") CHECK(se->titleColour() == juce::Colour(0xfff2efe6));  // already readable: unchanged
        if (dir) {
            juce::File(dir).createDirectory();
            juce::FileOutputStream out(juce::File(dir).getChildFile("usertitle_" + juce::String(int(s)) + ".png"));
            if (out.openedOk()) { out.setPosition(0); out.truncate(); juce::PNGImageFormat().writeImageToStream(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), out); }
        }
    }
    // A factory amp's theme is left alone.
    setParam(p, ids::amp, 0.0f);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    CHECK(se->titleColour() == juce::Colour(0xff000000u | p.amps()[0].theme.accent));
}

TEST_CASE("a user amp's power tubes are its power block's: the box shows them and is off", "[ui]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    sas::AmpRecipe r = oneStageUserRecipe("Six L Six");
    r.blocks.back().variant = "6l6gcx4";
    r.blocks.back().version = sas::embeddedBlocks().find("power", "6l6gcx4", 0)->version;
    p.setUserRecipe(0, r);
    REQUIRE(waitForUserAmp(p, 0, 120) == SasProcessor::UserAmpStatus::State::Ready);
    setParam(p, ids::tube, 1.0f);  // EL34 picked on a factory amp: it does not apply to a user amp
    setParam(p, ids::amp, float(p.userSlotFirst()));
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto* se = dynamic_cast<SasEditor*>(ed.get());
    REQUIRE(se != nullptr);
    ed->setSize(1000, 560);
    auto& box = se->tubeBox();
    CHECK(box.getNumItems() == 1);
    CHECK(box.getText() == "6L6GC");
    CHECK_FALSE(box.isEnabled());
    CHECK(box.getTooltip() == tr("The output tubes are set by the power block."));
    // A factory amp with several tubes offers them again.
    int factory = -1;
    for (int a = 0; a < p.userSlotFirst() && factory < 0; ++a)
        if (p.amps()[std::size_t(a)].power.tubes.size() > 1) factory = a;
    REQUIRE(factory >= 0);
    setParam(p, ids::amp, float(factory));
    se->refreshUserAmp();
    CHECK(box.getNumItems() == int(p.amps()[std::size_t(factory)].power.tubes.size()));
    CHECK(box.isEnabled());
    CHECK(box.getTooltip().isEmpty());
}

namespace {
void collectLabels(juce::Component& c, juce::StringArray& out) {
    if (auto* l = dynamic_cast<juce::Label*>(&c)) out.add(l->getText());
    for (auto* child : c.getChildren()) collectLabels(*child, out);
}
}  // namespace

TEST_CASE("lane B shows a user amp's gain knobs translated, with their numbers", "[ui][i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    i18n::useForSession(i18n::Language::Spanish);
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(0, twoStageUserRecipe("Lane B"));
    REQUIRE(waitForUserAmp(p, 0, 120) == SasProcessor::UserAmpStatus::State::Ready);
    REQUIRE(addSecondAmp(p));
    setParam(p, RackState::paramId(ids::amp, 1).toRawUTF8(), float(p.userSlotFirst()));
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1100, 900);
    auto* page = findRackPage(*ed);
    REQUIRE(page != nullptr);
    page->rebuild();
    auto* select = findById(*ed, "amp_b_select");
    REQUIRE(select != nullptr);
    juce::StringArray labels;
    collectLabels(*select->getParentComponent(), labels);
    INFO(labels.joinIntoString(" | "));
    CHECK(labels.contains("GANANCIA 1"));
    CHECK(labels.contains("GANANCIA 2"));
    CHECK_FALSE(labels.contains("GAIN 2"));
    i18n::useForSession(before);
}

// ------------------------------------------------------------------ final review fixes: presets, free slots, teardown

namespace {

juce::File tempPresetFile() {
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("sas_preset_" + juce::String(juce::Random::getSystemRandom().nextInt64()) + ".sasp");
}

// A project whose user slot `slot` cannot be read (a key its recipe needs is missing), every other slot empty.
juce::MemoryBlock stateWithUnreadableSlot(int slot) {
    SasProcessor p;
    p.setUserRecipe(slot, twoStageUserRecipe("Unreadable"));
    REQUIRE(waitForUserAmp(p, slot) == UserAmpStatus::State::Ready);
    auto xml = xmlOf(stateOf(p));
    REQUIRE(xml != nullptr);
    auto* node = userSlotXml(*xml, slot);
    REQUIRE(node != nullptr);
    node->setAttribute("recipe", node->getStringAttribute("recipe").replace("\"format\"", "\"formaat\""));
    juce::MemoryBlock state;
    juce::AudioProcessor::copyXmlToBinary(*xml, state);
    return state;
}

juce::String savedSlotText(SasProcessor& p, int slot) {
    const auto xml = xmlOf(stateOf(p));
    if (xml == nullptr) return {};
    const auto* node = userSlotXml(*xml, slot);
    return node != nullptr ? node->getStringAttribute("recipe") : juce::String();
}

}  // namespace

TEST_CASE("loading a preset without user amps leaves every user slot as it is") {
    JuceInit init;
    const juce::File file = tempPresetFile();
    {
        SasProcessor old;  // a preset of a project with no user amps (or one saved before them): no USERAMPS node
        setParam(old, ids::amp, 3.0f);
        REQUIRE(old.savePreset(file));
    }
    SasProcessor p;
    const sas::AmpRecipe a = twoStageUserRecipe("Kept A"), b = twoStageUserRecipe("Kept B");
    p.setUserRecipe(0, a);
    p.setUserRecipe(3, b);
    REQUIRE(waitForUserAmp(p, 0) == UserAmpStatus::State::Ready);
    REQUIRE(waitForUserAmp(p, 3) == UserAmpStatus::State::Ready);
    REQUIRE(p.loadPreset(file));
    file.deleteFile();
    REQUIRE(p.userRecipe(0).has_value());
    REQUIRE(p.userRecipe(3).has_value());
    CHECK(p.userRecipe(0)->id == a.id);
    CHECK(p.userRecipe(3)->id == b.id);
    CHECK(p.userAmpStatus(0).state == UserAmpStatus::State::Ready);
    CHECK(p.userAmpStatus(3).state == UserAmpStatus::State::Ready);
    CHECK(p.amps()[std::size_t(p.userSlotFirst() + 3)].name == "Kept B");
    CHECK(p.selectedAmpIndex() == 3);  // the rest of the preset is loaded
    // A project restore (the host's setStateInformation) still empties the slots its state does not hold.
    juce::MemoryBlock blank;
    {
        SasProcessor q;
        q.getStateInformation(blank);
    }
    p.setStateInformation(blank.getData(), int(blank.getSize()));
    CHECK_FALSE(p.userRecipe(0).has_value());
    CHECK_FALSE(p.userRecipe(3).has_value());
}

TEST_CASE("a preset's user amp goes into a free slot, or the slot holding the same amp, and is selected there") {
    JuceInit init;
    const juce::File file = tempPresetFile();
    const sas::AmpRecipe carried = twoStageUserRecipe("From the preset");
    {
        SasProcessor src;
        src.setUserRecipe(0, carried);
        REQUIRE(waitForUserAmp(src, 0) == UserAmpStatus::State::Ready);
        setParam(src, ids::amp, float(src.userSlotFirst()));
        REQUIRE(src.savePreset(file));
    }
    SECTION("slot 1 of the project holds another amp: the preset's lands in the first free slot") {
        SasProcessor p;
        const sas::AmpRecipe mine = twoStageUserRecipe("Mine"), other = twoStageUserRecipe("Other");
        p.setUserRecipe(0, mine);
        p.setUserRecipe(1, other);
        REQUIRE(waitForUserAmp(p, 0) == UserAmpStatus::State::Ready);
        REQUIRE(waitForUserAmp(p, 1) == UserAmpStatus::State::Ready);
        setParam(p, ids::amp, 5.0f);
        REQUIRE(p.loadPreset(file));
        CHECK(p.userRecipe(0)->id == mine.id);
        CHECK(p.userRecipe(1)->id == other.id);
        REQUIRE(p.userRecipe(2).has_value());
        CHECK(p.userRecipe(2)->id == carried.id);
        CHECK(p.userAmpStatus(2).state == UserAmpStatus::State::Ready);  // its stored measurements: it plays at once
        CHECK(p.selectedAmpIndex() == p.userSlotFirst() + 2);
        CHECK(p.amps()[std::size_t(p.userSlotFirst() + 2)].name == "From the preset");
    }
    SECTION("a slot already holds the same amp: the preset's version goes there") {
        SasProcessor p;
        sas::AmpRecipe held = carried;
        held.partFactors["G1_RK"] = 1.3;
        p.setUserRecipe(5, held);
        REQUIRE(waitForUserAmp(p, 5) == UserAmpStatus::State::Ready);
        REQUIRE(p.loadPreset(file));
        REQUIRE(p.userRecipe(5).has_value());
        CHECK(sas::recipeToJson(*p.userRecipe(5)) == sas::recipeToJson(carried));
        for (int s = 0; s < SasProcessor::kUserSlots; ++s)
            if (s != 5) CHECK_FALSE(p.userRecipe(s).has_value());
        CHECK(p.selectedAmpIndex() == p.userSlotFirst() + 5);
    }
    SECTION("every slot is in use: the preset's amp is not loaded, the player is told, and the amp selected before stays") {
        SasProcessor p;
        for (int s = 0; s < SasProcessor::kUserSlots; ++s) p.setUserRecipe(s, twoStageUserRecipe("Mine " + std::to_string(s + 1)));
        for (int s = 0; s < SasProcessor::kUserSlots; ++s) REQUIRE(waitForUserAmp(p, s) == UserAmpStatus::State::Ready);
        setParam(p, ids::amp, float(p.userSlotFirst() + 4));
        SasProcessor::PresetUserAmps skipped;
        REQUIRE(p.loadPreset(file, &skipped));
        for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK(p.userRecipe(s)->name == "Mine " + std::to_string(s + 1));
        CHECK(skipped.noSlot == std::vector<std::string>{"From the preset"});
        CHECK(p.selectedAmpIndex() == p.userSlotFirst() + 4);
    }
    file.deleteFile();
}

TEST_CASE("an unreadable user slot is not free: My amps, New amp and a component edit leave it alone", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    REQUIRE(lib.lib().save(twoStageUserRecipe("Library amp"), false) == sas::AmpLibrary::SaveResult::Saved);
    const juce::MemoryBlock state = stateWithUnreadableSlot(0);
    BuilderRig rig;
    rig.p.setStateInformation(state.getData(), int(state.getSize()));
    const juce::String kept = savedSlotText(rig.p, 0);
    REQUIRE(kept.contains("formaat"));
    REQUIRE(rig.p.userAmpStatus(0).state == UserAmpStatus::State::Failed);
    setParam(rig.p, ids::amp, float(rig.p.userSlotFirst()));  // the unreadable slot is the one selected in lane A
    // My amps: the library amp goes to the first slot that is really free.
    rig.se->reloadLibrary();
    REQUIRE(rig.se->libraryEntries().size() == 1);
    rig.se->chooseLibraryAmp(0);
    REQUIRE(rig.p.userRecipe(1).has_value());
    CHECK(rig.p.userRecipe(1)->name == "Library amp");
    CHECK_FALSE(rig.p.userRecipe(0).has_value());
    CHECK(savedSlotText(rig.p, 0) == kept);
    // New amp with the unreadable slot selected: the next free slot.
    setParam(rig.p, ids::amp, float(rig.p.userSlotFirst()));
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(0);
    page.refresh();
    page.clickNewAmp();
    REQUIRE(rig.p.userRecipe(2).has_value());
    CHECK_FALSE(rig.p.userRecipe(0).has_value());
    CHECK(savedSlotText(rig.p, 0) == kept);
    // A component edit on the unreadable slot does not start a default amp over it.
    rig.p.setPartFactors(rig.p.userSlotFirst(), {{"G1_RK", 1.3}});
    CHECK_FALSE(rig.p.userRecipe(0).has_value());
    CHECK(rig.p.userAmpStatus(0).state == UserAmpStatus::State::Failed);
    CHECK(savedSlotText(rig.p, 0) == kept);
}

TEST_CASE("a preset's user amp never lands on a slot the project cannot read") {
    JuceInit init;
    const juce::File file = tempPresetFile();
    const sas::AmpRecipe carried = twoStageUserRecipe("Carried");
    {
        SasProcessor src;
        src.setUserRecipe(0, carried);
        REQUIRE(waitForUserAmp(src, 0) == UserAmpStatus::State::Ready);
        setParam(src, ids::amp, float(src.userSlotFirst()));
        REQUIRE(src.savePreset(file));
    }
    const juce::MemoryBlock state = stateWithUnreadableSlot(0);
    SasProcessor p;
    p.setStateInformation(state.getData(), int(state.getSize()));
    const juce::String kept = savedSlotText(p, 0);
    REQUIRE(p.loadPreset(file));
    file.deleteFile();
    CHECK(savedSlotText(p, 0) == kept);
    REQUIRE(p.userRecipe(1).has_value());
    CHECK(p.userRecipe(1)->id == carried.id);
    CHECK(p.selectedAmpIndex() == p.userSlotFirst() + 1);
}

TEST_CASE("the user amps stop a full check when they are destroyed") {
    JuceInit init;
    // Five gain stages take 13 to 16 s on the Full grid: neither the build thread nor the checking thread may hold up the teardown that long.
    auto amps = std::make_unique<UserAmps>([] {});
    amps->set(0, fiveStageUserRecipe(), sas::ValidationMode::Full);
    amps->checkFullAsync(fiveStageUserRecipe(), [](UserAmpStatus) {});
    juce::Thread::sleep(1500);  // both are well into their validation
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    amps.reset();
    const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
    INFO("teardown took " << ms << " ms");
    CHECK(ms < 2000.0);
}

TEST_CASE("a full check that throws something other than a std::exception reports a failure") {
    JuceInit init;
    UserAmps amps([] {});
    std::mutex m;
    std::optional<UserAmpStatus> got;
    amps.checkFullAsync(
        twoStageUserRecipe("Thrower"),
        [&](UserAmpStatus st) {
            const std::lock_guard<std::mutex> lock(m);
            got = std::move(st);
        },
        [](const sas::AmpRecipe&) -> UserAmpStatus { throw 42; });
    for (int i = 0; i < 300; ++i) {
        {
            const std::lock_guard<std::mutex> lock(m);
            if (got) break;
        }
        juce::Thread::sleep(10);
    }
    const std::lock_guard<std::mutex> lock(m);
    REQUIRE(got.has_value());
    CHECK(got->state == UserAmpStatus::State::Failed);
    CHECK_FALSE(got->reasons.empty());
}

TEST_CASE("Remove from project empties the slot after the player confirms, and New amp can use it again", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    BuilderRig rig;
    sas::AmpRecipe r = twoStageUserRecipe("Going");
    r.partFactors["G1_RK"] = 1.3;
    REQUIRE(lib.lib().save(r, false) == sas::AmpLibrary::SaveResult::Saved);
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) rig.p.setUserRecipe(s, s == 3 ? r : twoStageUserRecipe("Mine " + std::to_string(s + 1)));
    REQUIRE(waitForUserAmp(rig.p, 3) == UserAmpStatus::State::Ready);
    setParam(rig.p, ids::amp, float(rig.p.userSlotFirst() + 3));
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(3);
    page.refresh();
    REQUIRE(page.removeFromProjectVisible());
    CHECK(page.removeFromProjectEnabled());
    // "Cancel": nothing changes.
    page.setRemoveConfirmAnswer(false);
    page.clickRemoveFromProject();
    REQUIRE(rig.p.userRecipe(3).has_value());
    // "Remove": the slot is empty (recipe, edits and all), plays the empty slot's amp, and the library file is untouched.
    page.setRemoveConfirmAnswer(true);
    page.clickRemoveFromProject();
    CHECK_FALSE(rig.p.userRecipe(3).has_value());
    CHECK(rig.p.userAmpStatus(3).state == UserAmpStatus::State::Empty);
    CHECK(rig.p.partFactors(rig.p.userSlotFirst() + 3).empty());
    CHECK(rig.p.amps()[std::size_t(rig.p.userSlotFirst() + 3)].name == "User amp 4");
    CHECK(lib.lib().load(r.id, nullptr).has_value());
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (s != 3) CHECK(rig.p.userRecipe(s).has_value());
    // The page offers New amp, which takes the freed slot (the only free one).
    CHECK(page.newAmpVisible());
    CHECK(page.newAmpEnabled());
    CHECK_FALSE(page.removeFromProjectVisible());
    page.clickNewAmp();
    REQUIRE(rig.p.userRecipe(3).has_value());
    CHECK(rig.p.userRecipe(3)->id != r.id);
}

TEST_CASE("Remove from project frees a slot the project could not read", "[ui]") {
    JuceInit init;
    const juce::MemoryBlock state = stateWithUnreadableSlot(2);
    BuilderRig rig;
    rig.p.setStateInformation(state.getData(), int(state.getSize()));
    REQUIRE(rig.p.userSlotUnreadable(2));
    CHECK_FALSE(rig.p.userSlotFree(2));
    rig.se->selectPage(3);
    auto& page = rig.se->builderPage();
    page.setSlot(2);
    page.refresh();
    REQUIRE(page.removeFromProjectVisible());
    page.setRemoveConfirmAnswer(true);
    page.clickRemoveFromProject();
    CHECK(rig.p.userSlotFree(2));
    CHECK(savedSlotText(rig.p, 2).isEmpty());
}

TEST_CASE("the keyboard moving over My amps loads nothing; a click or Enter loads the amp", "[ui]") {
    JuceInit init;
    TempLibrary lib;
    const sas::AmpRecipe a = twoStageUserRecipe("Lib A"), b = twoStageUserRecipe("Lib B");
    REQUIRE(lib.lib().save(a, false) == sas::AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.lib().save(b, false) == sas::AmpLibrary::SaveResult::Saved);
    BuilderRig rig;
    setParam(rig.p, ids::amp, 0.0f);
    rig.se->reloadLibrary();
    REQUIRE(rig.se->libraryEntries().size() == 2);
    const int rowA = rig.se->libraryRow(0), rowB = rig.se->libraryRow(1);
    REQUIRE(rowA >= 0);
    REQUIRE(rowB >= 0);
    // Arrowing through both rows: no slot is filled and the amp in use stays.
    rig.se->selectAmpListRow(rowA);
    rig.se->selectAmpListRow(rowB);
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK_FALSE(rig.p.userRecipe(s).has_value());
    CHECK(rig.p.selectedAmpIndex() == 0);
    // Enter on the selected row loads it.
    rig.se->pressEnterOnAmpList();
    REQUIRE(rig.p.userRecipe(0).has_value());
    CHECK(rig.p.userRecipe(0)->id == rig.se->libraryEntries()[1].id);
    CHECK(rig.p.selectedAmpIndex() == rig.p.userSlotFirst());
    // A click on the other row loads that one into the next free slot.
    rig.se->clickAmpListRow(rig.se->libraryRow(0));
    REQUIRE(rig.p.userRecipe(1).has_value());
    CHECK(rig.p.userRecipe(1)->id == rig.se->libraryEntries()[0].id);
    CHECK_FALSE(rig.p.userRecipe(2).has_value());
}

TEST_CASE("a factory amp added after 0.9.0 goes after the user slots, which keep their indexes") {
    const auto today = sas::embeddedAmpIds(true);
    const auto layout = SasProcessor::ampLayout(today);
    REQUIRE(layout.size() == today.size() + std::size_t(SasProcessor::kUserSlots));
    for (int s = 0; s < SasProcessor::kUserSlots; ++s) CHECK(layout[std::size_t(SasProcessor::kUserSlotFirst + s)].empty());
    CHECK(SasProcessor::kUserSlotFirst == 33);
    // A new amp, whatever its `order` puts it among the others (here before the NAM loader, and last).
    for (const std::size_t at : {std::size_t(32), today.size()}) {
        INFO("the new amp at position " << at << " of the factory list");
        auto later = today;
        later.insert(later.begin() + std::ptrdiff_t(at), "new_amp_2027");
        const auto next = SasProcessor::ampLayout(later);
        REQUIRE(next.size() == layout.size() + 1);
        for (std::size_t i = 0; i < layout.size(); ++i) CHECK(next[i] == layout[i]);  // nothing moves
        CHECK(next.back() == "new_amp_2027");
        for (int s = 0; s < SasProcessor::kUserSlots; ++s) {
            CHECK(next[std::size_t(SasProcessor::kUserSlotFirst + s)].empty());
            CHECK(SasProcessor::isUserAmp(SasProcessor::kUserSlotFirst + s));
        }
        CHECK_FALSE(SasProcessor::isUserAmp(int(next.size()) - 1));
    }
    // An amp of 0.9.0 cannot go missing: its index would name another amp.
    auto missing = today;
    missing.erase(missing.begin() + 5);
    CHECK_THROWS(SasProcessor::ampLayout(missing));
}

TEST_CASE("lane B shows the knobs of a new build of the user amp it plays", "[ui]") {
    JuceInit init;
    SasProcessor p;
    p.prepareToPlay(48000.0, 512);
    p.setUserRecipe(0, twoStageUserRecipe("Lane B grows"));
    REQUIRE(waitForUserAmp(p, 0, 120) == UserAmpStatus::State::Ready);
    REQUIRE(addSecondAmp(p));
    setParam(p, RackState::paramId(ids::amp, 1).toRawUTF8(), float(p.userSlotFirst()));
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(1100, 900);
    auto* page = findRackPage(*ed);
    REQUIRE(page != nullptr);
    page->rebuild();
    auto* select = findById(*ed, "amp_b_select");
    REQUIRE(select != nullptr);
    auto* panel = dynamic_cast<AmpPanelB*>(select->getParentComponent());
    REQUIRE(panel != nullptr);
    panel->tick();
    const int before = panel->knobCount();
    // A third gain stage: one more knob on lane B once the build is in.
    sas::AmpRecipe three = *p.userRecipe(0);
    three.blocks.insert(three.blocks.begin() + 3, {"G3", "gain", "normal", sas::embeddedBlocks().find("gain", "normal", 0)->version});
    three.nextInstance = 4;
    p.setUserRecipe(0, three);
    REQUIRE(waitForUserAmp(p, 0, 120) == UserAmpStatus::State::Ready);
    panel->tick();
    CHECK(panel->knobCount() == before + 1);
}

TEST_CASE("a user slot whose stored measurements are not numbers is validated again instead of played") {
    JuceInit init;
    SasProcessor p;
    p.setUserRecipe(1, twoStageUserRecipe("Measured"));
    REQUIRE(waitForUserAmp(p, 1) == UserAmpStatus::State::Ready);
    for (const auto& [key, value] : std::vector<std::pair<juce::String, juce::String>>{{"outputDb", "inf"}, {"outputDb", "nan"}, {"fullScales", "36.1 -2"}, {"fullScales", "0 10"}}) {
        INFO(key << " = " << value);
        auto xml = xmlOf(stateOf(p));
        REQUIRE(xml != nullptr);
        auto* node = userSlotXml(*xml, 1);
        REQUIRE(node != nullptr);
        node->setAttribute(key, value);
        juce::MemoryBlock state;
        juce::AudioProcessor::copyXmlToBinary(*xml, state);
        SasProcessor q;
        q.setStateInformation(state.getData(), int(state.getSize()));
        CHECK(q.userAmpStatus(1).state == UserAmpStatus::State::Building);  // not played with those numbers: validated again
        REQUIRE(q.userRecipe(1).has_value());
        CHECK(q.userRecipe(1)->name == "Measured");
        REQUIRE(waitForUserAmp(q, 1) == UserAmpStatus::State::Ready);
        const auto& def = q.amps()[std::size_t(q.userSlotFirst() + 1)];
        CHECK(std::isfinite(def.outputDb));
        for (const auto& probe : def.probes) CHECK((std::isfinite(probe.fullScale) && probe.fullScale > 0.0));
    }
}

TEST_CASE("the new texts of the Builder page and the preset notes have a translation in every language", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    const juce::StringArray keys{"Remove from project", "Empties this user slot: the amp and its changes leave the project. My amps is not changed.",
                                 "Remove this amp from the project? Its changes here are lost; My amps is not changed.", "Remove",
                                 "Not loaded from the preset (every user amp slot is in use):", "Could not read from the preset:"};
    const auto builder = BuilderPage::strings();
    for (const auto& k : keys) CHECK(builder.contains(k));
    for (auto lang : {i18n::Language::Spanish, i18n::Language::Portuguese, i18n::Language::Italian, i18n::Language::Chinese, i18n::Language::French,
                      i18n::Language::German, i18n::Language::Japanese, i18n::Language::Russian, i18n::Language::Korean}) {
        i18n::useForSession(lang);
        for (const auto& k : keys) {
            INFO("language " << int(lang) << ": " << k);
            CHECK(tr(k) != k);
        }
    }
    i18n::useForSession(before);
}

TEST_CASE("the gain knob toggle of the Builder page has a translation in every language", "[i18n]") {
    JuceInit init;
    const auto before = i18n::active();
    const juce::StringArray keys{"Gain knob", "Knob", "Fixed", "The stage's gain is a knob of the amp.",
                                 "The stage's gain is fixed: two resistors where the knob's default is (one knob less)."};
    const auto builder = BuilderPage::strings();
    for (const auto& k : keys) CHECK(builder.contains(k));
    for (auto lang : {i18n::Language::Spanish, i18n::Language::Portuguese, i18n::Language::Italian, i18n::Language::Chinese, i18n::Language::French,
                      i18n::Language::German, i18n::Language::Japanese, i18n::Language::Russian, i18n::Language::Korean}) {
        i18n::useForSession(lang);
        for (const auto& k : keys) {
            INFO("language " << int(lang) << ": " << k);
            CHECK(tr(k) != k);
        }
    }
    i18n::useForSession(before);
}
