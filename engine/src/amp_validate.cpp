#include "sas/amp_validate.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <sstream>
#include <tuple>

#include "sas/amp.h"
#include "sas/cab.h"
#include "sas/netlist.h"
#include "sas/oversample.h"

namespace sas {

namespace {

constexpr double kHostFs = 48000.0;  // the amp runs at twice this, as in the chain's Normal quality
constexpr double kPi = 3.14159265358979;

// The thresholds, calibrated on the factory amps (the test "every factory amp passes validation"; measured 2026-12-01):
// The largest speaker voltage (untrimmed) that 2 s of silence may reach in their last second (the first holds the power-up or the knob
// move). The factory amps' worst is 0.096 V (German Fireball with every gain pot at 0.8; then JTM45 0.087 V, Bassbreaker 0.061 V, the
// rest under 0.03 V): 0.2 V leaves 6.4 dB over it. A squealing or motorboating amp swings volts.
constexpr double kSilenceFloorVolts = 0.2;
// A gain stage's plate idles inside this part of the preamp rail: near 0 the tube is saturated (no plate load, a shorted cathode), near
// the rail it is cut off. The factory amps' gain plates idle at 28 % (SVT V3B) to 92 % (Super Lead V2B) of it.
constexpr double kPlateMinFraction = 0.05, kPlateMaxFraction = 0.95;
// The level of the loudness test's reference (tests/test_chain.cpp: the first factory amp, the British 800, jack 0, its own trim, the
// three-sine 0.1 V guitar signal; rms of the chain's output over the second half, dB re digital full scale). The test "level matching puts
// a built amp at the reference" measures it again through the chain.
constexpr double kReferenceLevelDb = -6.4486;

constexpr double kHotVolts = 0.3, kHotHz = 220.0;
constexpr double kGridPositions[] = {0.2, 0.5, 0.8};
constexpr double kRampSeconds = 0.04, kGridSeconds = 0.15, kSilenceSeconds = 2.0;

double db(double x) { return 20.0 * std::log10(std::max(x, 1e-30)); }

std::string fmt(double v, int digits = 3) {
    std::ostringstream s;
    s.precision(digits);
    s << v;
    return s.str();
}

// A gain stage's plate: a triode of the preamp's netlists whose plate is not a supply node (the rail source's node, any other V supply's
// node, or a node decoupled to ground by 1 uF or more): a cathode follower's plate sits on one and is left out.
struct Plate {
    std::string label;  // "V2 (G2_V)": the probe on the plate, if any, and the triode
    std::size_t stage = 0;
    Node node = 0;
    double idle = 0;
};

std::vector<std::string> tokens(const std::string& line) {
    std::vector<std::string> t;
    std::istringstream in(line.substr(0, line.find(';')));
    for (std::string w; in >> w;) t.push_back(w);
    return t;
}

std::vector<Plate> findPlates(const AmpDef& def, const std::vector<std::string>& texts, const std::vector<ParsedNetlist>& nets) {
    std::vector<Plate> plates;
    std::vector<std::string> seen;
    for (std::size_t st = 0; st < texts.size(); ++st) {
        std::map<std::string, double> params;
        std::vector<std::vector<std::string>> lines;
        std::istringstream in(texts[st]);
        for (std::string line; std::getline(in, line);) {
            auto t = tokens(line);
            if (t.empty() || t[0][0] == '*') continue;
            if (t[0] == ".param") {
                std::string rest;
                for (std::size_t i = 1; i < t.size(); ++i) rest += t[i];
                const auto eq = rest.find('=');
                if (eq != std::string::npos) {
                    try { params[rest.substr(0, eq)] = evalExpression(rest.substr(eq + 1), params); } catch (const std::exception&) {}
                }
                continue;
            }
            lines.push_back(std::move(t));
        }
        std::vector<std::string> supply;
        for (const auto& t : lines) {
            if (t.size() > 2 && (t[0] == "V" || (t[0] == "S" && t[1] == def.preamp.railSource))) supply.push_back(t[2]);  // DC supplies
            if (t[0] == "C" && t.size() > 4 && (t[3] == "0" || t[3] == "gnd" || t[2] == "0" || t[2] == "gnd")) {
                double f = 0;
                try { f = evalExpression(t[4], params); } catch (const std::exception&) {}
                if (f >= 1e-6) supply.push_back(t[2] == "0" || t[2] == "gnd" ? t[3] : t[2]);
            }
        }
        for (const auto& t : lines) {
            if (t[0] != "T" || t.size() < 5) continue;
            const std::string& p = t[3];
            if (std::find(supply.begin(), supply.end(), p) != supply.end()) continue;
            if (std::find(seen.begin(), seen.end(), p) != seen.end()) continue;
            if (!nets[st].nodes.count(p)) continue;
            seen.push_back(p);
            std::string label = t[1];
            for (const auto& pr : def.probes)
                if (pr.node == p) label = pr.label + " (" + t[1] + ")";
            plates.push_back({label, st, nets[st].node(p), 0.0});
        }
    }
    return plates;
}

// The amp as the chain's Normal quality runs it: the full circuits with triode tables at twice the host rate, behind the 2x oversampler.
class Bench {
public:
    explicit Bench(const AmpDef& def) : def_(def), amp_(def, 2.0 * kHostFs, false, true), cab_(float(kHostFs)) {
        double compDb = def.preamp.jacks.empty() ? 0.0 : def.preamp.jacks[0].levelDb;
        for (const auto& sd : def.preamp.selectors)
            if (!sd.positions.empty()) compDb += sd.positions[0].levelDb;
        comp_ = std::pow(10.0, compDb / 20.0);
        for (const auto& k : def.preamp.knobs) knobs_.push_back(k.def);
        for (const auto& k : def.power.knobs) powerKnobs_.push_back(k.def);
        apply(knobs_);
        amp_.setJack(0);
        for (std::size_t i = 0; i < def.preamp.selectors.size(); ++i) amp_.setSelector(i, 0);
        amp_.setSourceOhms(def.preamp.sourceOhmsDefault);
        amp_.setGuitar(0, 4, false);
    }
    FullAmp& amp() { return amp_; }
    const std::vector<double>& knobs() const { return knobs_; }

    // One host sample of guitar volts in; speaker volts out.
    double step(double vin) {
        const double v = os_.process(float(vin), [&](float s) { return float(amp_.process(double(s) * comp_)); });
        if (!std::isfinite(v)) finite_ = false;
        return v;
    }
    // The same through the chain's output path at trim 0 (volts / 100, then the cab filter): what the loudness test measures.
    double stepOut(double vin) { return double(cab_.process(float(step(vin) / 100.0))); }
    bool finite() const { return finite_; }

    // Moves the knobs to `to` over kRampSeconds in the chain's control periods (32 host samples), playing `signal` meanwhile.
    template <class F>
    void ramp(const std::vector<double>& to, F&& signal) {
        const std::vector<double> from = knobs_;
        const int periods = int(kRampSeconds * kHostFs / 32.0);
        std::vector<double> k(from.size());
        for (int p = 1; p <= periods; ++p) {
            for (std::size_t i = 0; i < k.size(); ++i) k[i] = from[i] + (to[i] - from[i]) * double(p) / double(periods);
            apply(k);
            for (int s = 0; s < 32; ++s) step(signal());
        }
        knobs_ = to;
        apply(knobs_);
    }

private:
    void apply(const std::vector<double>& k) { amp_.setKnobs(k, def_.power.presenceDefault, powerKnobs_); }
    const AmpDef& def_;
    FullAmp amp_;
    Oversampler os_{1};
    CabFilter cab_;
    double comp_ = 1.0;
    std::vector<double> knobs_, powerKnobs_;
    bool finite_ = true;
};

class Sine {
public:
    Sine(double volts, double hz) : a_(volts), w_(2.0 * kPi * hz / kHostFs) {}
    double operator()() { return a_ * std::sin(w_ * double(n_++)); }

private:
    double a_, w_;
    std::uint64_t n_ = 0;
};

std::vector<std::uint64_t> failuresByStage(FullAmp& amp) {
    std::vector<std::uint64_t> f;
    for (std::size_t i = 0; i < amp.pre().stageCount(); ++i) f.push_back(amp.pre().solver(i).newtonFailures);
    f.push_back(amp.power().solver().newtonFailures);
    return f;
}

}  // namespace

ValidationResult validateAmp(const AmpDef& def, const std::vector<std::string>& knobGainNames) {
    ValidationResult r;
    for (const auto& p : def.probes) r.probeFullScales.push_back(p.fullScale);
    r.outputDb = def.outputDb;

    // The preamp's netlists in the solver's order (the circuit in front, run only with its selector, is left out).
    std::vector<std::string> texts{def.preamp.netlistText};
    for (const auto& s : def.preamp.stages) texts.push_back(s.netlistText);
    std::vector<ParsedNetlist> nets;
    try {
        for (const auto& t : texts) nets.push_back(parseNetlist(t));
    } catch (const std::exception& e) {
        r.reasons.push_back(std::string("a netlist does not parse: ") + e.what());
        return r;
    }
    std::vector<Plate> plates = findPlates(def, texts, nets);
    // What a solver is called in a reason: the preamp's (in signal order), then the circuit in front of it (if any), then the power amp.
    std::size_t nSolvers = texts.size();  // set below: the preamp's solvers; the power amp is the next index
    auto stageName = [&](std::size_t st) {
        if (st >= nSolvers) return std::string("the power amp");
        if (st >= texts.size()) return std::string("the circuit in front of the preamp");
        std::string s;
        for (const auto& p : plates)
            if (p.stage == st) s += (s.empty() ? "" : ", ") + p.label;
        return s.empty() ? "preamp section " + std::to_string(st + 1) : "stage " + s;
    };

    std::unique_ptr<Bench> bench;
    try {
        bench = std::make_unique<Bench>(def);
    } catch (const std::exception& e) {
        r.reasons.push_back(std::string("the circuit has no DC operating point (") + e.what() + "): try fewer stages or other blocks");
        return r;
    }
    FullAmp& amp = bench->amp();
    nSolvers = amp.pre().stageCount();
    for (std::size_t i = 0; i < nSolvers; ++i)
        if (!amp.pre().solver(i).dcConverged) r.reasons.push_back(stageName(i) + " has no DC operating point: try another block there");
    if (!r.reasons.empty()) return r;

    // The knobs of the grid.
    std::vector<std::size_t> gains;
    for (const auto& n : knobGainNames)
        for (std::size_t k = 0; k < def.preamp.knobs.size(); ++k)
            if (def.preamp.knobs[k].name == n && std::find(gains.begin(), gains.end(), k) == gains.end()) gains.push_back(k);
    std::vector<double> base = bench->knobs();
    for (std::size_t k = 0; k < def.preamp.knobs.size(); ++k)
        if (def.preamp.knobs[k].name == "master") base[k] = 0.5;
    const std::vector<double> defaults = bench->knobs();

    const std::size_t nProbes = amp.pre().probeCount();
    auto clearProbes = [&] { for (std::size_t i = 0; i < nProbes; ++i) (void)amp.pre().takeProbePeak(i); };
    auto readProbes = [&] {
        std::vector<double> v;
        for (std::size_t i = 0; i < nProbes; ++i) v.push_back(amp.pre().takeProbePeak(i));
        return v;
    };
    auto silent = [] { return 0.0; };

    // 2 s of silence: the largest speaker volts in the last second (the first one holds the power-up and the tail of what played before).
    auto silence = [&](std::vector<double>& probePeaks) {
        const std::size_t n = std::size_t(kSilenceSeconds * kHostFs);
        double peak = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (i == n / 2) clearProbes();
            const double v = bench->step(0.0);
            if (i >= n / 2) peak = std::max(peak, std::abs(v));
        }
        probePeaks = readProbes();
        return peak;
    };

    struct Failure { std::string where; std::uint64_t count = 0; };
    std::vector<Failure> failures(nSolvers + 1);  // per solver, in failuresByStage's order (the power amp last)
    auto countFailures = [&](const std::vector<std::uint64_t>& before, const std::string& where) {
        const auto after = failuresByStage(amp);
        for (std::size_t i = 0; i < failures.size(); ++i)
            if (after[i] > before[i]) {
                if (failures[i].count == 0) failures[i].where = where;
                failures[i].count += after[i] - before[i];
            }
    };
    auto describe = [&](const std::vector<double>& knobs) {
        std::string s;
        for (std::size_t k : gains) s += (s.empty() ? "" : ", ") + def.preamp.knobs[k].name + " " + fmt(knobs[k] * 10.0, 2);
        return s.empty() ? std::string("the default knobs") : s;
    };

    // 1. Silence at the default knobs; the plates' idle.
    auto f0 = failuresByStage(amp);
    std::vector<double> silentProbes;
    const double silenceDefaults = silence(silentProbes);
    countFailures(f0, "with no input");
    const double rail = amp.power().railX();
    for (auto& p : plates) p.idle = amp.pre().solver(p.stage).voltage(p.node);

    // 2. Silence with every gain pot at 0.8 (before any signal has played: what is left is the amp's own, not the tail of a hot note in
    // a reverb tank or a supply recovering), then back to the defaults.
    std::vector<double> loud = base;
    for (std::size_t g : gains) loud[g] = kGridPositions[std::size(kGridPositions) - 1];
    f0 = failuresByStage(amp);
    bench->ramp(loud, silent);
    std::vector<double> silentLoudProbes;
    const double silenceLoud = silence(silentLoudProbes);
    bench->ramp(defaults, silent);
    countFailures(f0, "with no input");

    // 3. The level at the reference input (the loudness test's signal and measure).
    f0 = failuresByStage(amp);
    double acc = 0;
    {
        const std::size_t n = 60000;
        for (std::size_t i = 0; i < n; ++i) {
            const double t = double(i) / kHostFs;
            const double x = 0.1 * (0.6 * std::sin(2 * kPi * 110.0 * t) + 0.3 * std::sin(2 * kPi * 330.7 * t + 0.4) + 0.1 * std::sin(2 * kPi * 1234.5 * t));
            const double y = double(float(bench->stepOut(x)));
            if (i >= n / 2) acc += y * y;
        }
        r.outputDb = kReferenceLevelDb - db(std::sqrt(acc / double(n - n / 2)));
    }
    countFailures(f0, "at the reference input");

    // 4. The probes' full scales from a hot signal at the default knobs (as the [.calibrate] test and gen_circuits.py --calibrate): the
    // swing of the second 0.3 s at 0.35 of full scale; a stage that hardly swings (under 0.5 V) keeps its full scale.
    f0 = failuresByStage(amp);
    Sine hot(kHotVolts, kHotHz);
    std::vector<double> hotProbes;
    {
        const std::size_t n = 14400;
        for (std::size_t i = 0; i < n; ++i) bench->step(hot());
        clearProbes();
        for (std::size_t i = 0; i < n; ++i) bench->step(hot());
        hotProbes = readProbes();
        for (std::size_t i = 0; i < def.probes.size() && i < hotProbes.size(); ++i)
            if (hotProbes[i] > 0.5) {
                const double cap = def.probes[i].label == "PHASE" ? 130.0 : def.probes[i].label == "POWER" ? 450.0 : 1e9;
                r.probeFullScales[i] = std::min(hotProbes[i] / 0.35, cap);
            }
    }
    countFailures(f0, "with " + describe(defaults) + " at " + fmt(kHotVolts) + " V");

    // 5. The hot signal at every grid position (every combination of the gain pots at 0.2 / 0.5 / 0.8).
    std::vector<std::size_t> at(gains.size(), 0);
    for (;;) {
        std::vector<double> k = base;
        for (std::size_t g = 0; g < gains.size(); ++g) k[gains[g]] = kGridPositions[at[g]];
        f0 = failuresByStage(amp);
        bench->ramp(k, hot);
        for (std::size_t i = 0, n = std::size_t(kGridSeconds * kHostFs); i < n; ++i) bench->step(hot());
        countFailures(f0, "with " + describe(k) + " at " + fmt(kHotVolts) + " V");
        std::size_t g = 0;
        while (g < at.size() && ++at[g] == std::size(kGridPositions)) at[g++] = 0;
        if (g == at.size()) break;
    }

    // The reasons.
    if (!bench->finite()) r.reasons.push_back("the output is not a number: the circuit does not solve");
    for (std::size_t i = 0; i < failures.size(); ++i)
        if (failures[i].count > 0)
            r.reasons.push_back(stageName(i) + " does not solve " + failures[i].where + " (" +
                                std::to_string(failures[i].count) + " failed samples): try a cold stage or fewer stages");
    for (const auto& [peak, probes, when] : {std::tuple{silenceDefaults, &silentProbes, std::string("at the default knobs")},
                                              std::tuple{silenceLoud, &silentLoudProbes, "with " + describe(loud)}}) {
        if (peak <= kSilenceFloorVolts) continue;
        // The first stage (in signal order) that swings with no input as much as a tenth of its swing with the hot signal.
        std::string where;
        for (std::size_t i = 0; i < def.probes.size() && i < probes->size() && i < hotProbes.size(); ++i)
            if ((*probes)[i] > 1e-3 && (*probes)[i] > 0.1 * hotProbes[i]) {
                where = "stage " + def.probes[i].label;
                for (const auto& p : plates)
                    if (p.label.rfind(def.probes[i].label + " (", 0) == 0) where = "stage " + p.label;
                break;
            }
        r.reasons.push_back((where.empty() ? std::string("the amp") : where) + " squeals with no input " + when + " (" + fmt(peak) +
                            " V at the speaker, the limit is " + fmt(kSilenceFloorVolts) + " V): try a cold stage or fewer stages");
    }
    for (const auto& p : plates) {
        const double f = p.idle / rail;
        if (f < kPlateMinFraction)
            r.reasons.push_back("stage " + p.label + " is saturated: its plate idles at " + fmt(p.idle) + " V, " + fmt(100.0 * f, 2) +
                                " % of the rail (it needs a plate load and a cathode resistor)");
        else if (f > kPlateMaxFraction)
            r.reasons.push_back("stage " + p.label + " is cut off: its plate idles at " + fmt(p.idle) + " V, " + fmt(100.0 * f, 3) +
                                " % of the rail");
    }
    r.ok = r.reasons.empty();
    return r;
}

void applyValidation(AmpDef& def, const ValidationResult& result) {
    def.outputDb = result.outputDb;
    for (std::size_t i = 0; i < def.probes.size() && i < result.probeFullScales.size(); ++i) def.probes[i].fullScale = result.probeFullScales[i];
}

}  // namespace sas
