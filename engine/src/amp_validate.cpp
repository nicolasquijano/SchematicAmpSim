#include "sas/amp_validate.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <sstream>

#include "sas/amp.h"
#include "sas/cab.h"
#include "sas/netlist.h"
#include "sas/oversample.h"

namespace sas {

namespace {

constexpr double kHostFs = 48000.0;  // the amp runs at twice this, as in the chain's Normal quality
constexpr double kPi = 3.14159265358979;

// The thresholds, calibrated on the factory amps (the test "every factory amp passes validation"; measured 2026-12-01, the numbers are in
// .superpowers/sdd/2026-12-01-amp-builder/task-5-report.md):
// The largest speaker voltage (untrimmed) that silence may still reach in the last second of 2 s (the first holds the power-up or the
// kick). The factory amps' worst that does not die away is 0.10 V (German Fireball after the kick with every gain pot at 0.8: its hum;
// then JTM45 0.087 V, Bassbreaker 0.061 V at the defaults): 0.2 V leaves 6 dB over it. A squealing or motorboating amp swings volts.
constexpr double kSilenceFloorVolts = 0.2;
// A gain stage's plate idles inside this part of the preamp rail: near 0 the tube is saturated (no plate load, a shorted cathode), near
// the rail it is cut off. The factory amps' gain plates idle at 28 % (SVT V3B) to 92 % (Super Lead V2B) of it.
constexpr double kPlateMinFraction = 0.05, kPlateMaxFraction = 0.95;
// The level of the loudness test's reference (tests/test_chain.cpp: the first factory amp, the British 800, jack 0, its own trim, the
// three-sine 0.1 V guitar signal; rms of the chain's output over the second half, dB re digital full scale). The test "level matching puts
// a built amp at the reference" measures it again through the chain.
constexpr double kReferenceLevelDb = -6.4486;
// The hum as it will be heard: the peak of the silence at the default knobs through the chain's output path (volts / 100, the cab
// filter) times the amp's trim, in digital full scale. The factory amps' worst is 0.00126 (Bassbreaker; then JTM45 0.00090, Twin
// 0.00045, the rest under 0.0003): 0.0026 (-52 dBFS) leaves 6.3 dB over it. A quiet built amp lifted by a big trim fails here.
constexpr double kTrimmedHumFloor = 0.0026;
// The most trim a built amp may take: only a backstop against a dead amp (an open coupling cap gives an output near zero and a trim of
// hundreds of dB); the trimmed hum above is the real guard. It is far over the factory amps' 28.8 dB (Jazz Clean 120; British Dual 100
// 24.4 dB) because built amps are quieter: a single normal gain stage into a passive stack needs 50 to 60 dB, and the spec lets the user
// build from one gain stage up.
constexpr double kMaxOutputDb = 60.0;
// After a kick (a burst of the hot signal) with every gain pot at 0.8, what is left over kSilenceFloorVolts must die away: the peak of
// the last 0.5 s of the silence must be under this fraction of the 0.5 s before it. A squeal holds or grows (1.0 to 1.14 measured); a
// reverb tail decays (Deluxe Reverb and Twin: 0.378, the only factory amps over the floor after the kick): 0.8 leaves 6.5 dB over them.
constexpr double kHoldRatio = 0.8;

constexpr double kHotVolts = 0.3, kHotHz = 220.0;
constexpr double kGridPositions[] = {0.2, 0.5, 0.8};
constexpr double kRampSeconds = 0.04, kGridSeconds = 0.15, kSilenceSeconds = 2.0, kKickSeconds = 0.05;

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

// Thrown by Bench::step when the caller's stop predicate says so; validateAmp catches it (not a std::exception, so no other handler does).
struct Stopped {};

// The amp as the chain's Normal quality runs it: the full circuits with triode tables at twice the host rate, behind the 2x oversampler.
class Bench {
public:
    Bench(const AmpDef& def, const std::function<bool()>& stop)
        : def_(def), stop_(stop), amp_(def, 2.0 * kHostFs, false, true), cab_(float(kHostFs)) {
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
        if (stop_ && (++steps_ & 1023u) == 0 && stop_()) throw Stopped{};
        const double v = os_.process(float(vin), [&](float s) { return float(amp_.process(double(s) * comp_)); });
        if (!std::isfinite(v)) finite_ = false;
        last_ = v;
        return v;
    }
    double lastVolts() const { return last_; }  // the speaker volts of the last step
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
    const std::function<bool()>& stop_;
    std::uint32_t steps_ = 0;
    FullAmp amp_;
    Oversampler os_{1};
    CabFilter cab_;
    double comp_ = 1.0, last_ = 0.0;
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

// The grid positions of `mode` for `n` gain pots: per pot, an index into kGridPositions (0: 0.2, 1: 0.5, 2: 0.8). Full: every
// combination, the first pot fastest. Reduced: all at 0.5, each pot alone at 0.2 and at 0.8, all at 0.2, all at 0.8; each position once.
std::vector<std::vector<std::size_t>> gridOf(std::size_t n, ValidationMode mode) {
    std::vector<std::vector<std::size_t>> grid;
    if (mode == ValidationMode::Full) {
        std::vector<std::size_t> at(n, 0);
        for (;;) {
            grid.push_back(at);
            std::size_t g = 0;
            while (g < at.size() && ++at[g] == std::size(kGridPositions)) at[g++] = 0;
            if (g == at.size()) break;
        }
        return grid;
    }
    auto add = [&](const std::vector<std::size_t>& at) {
        if (std::find(grid.begin(), grid.end(), at) == grid.end()) grid.push_back(at);
    };
    add(std::vector<std::size_t>(n, 1));
    for (std::size_t g = 0; g < n; ++g)
        for (std::size_t p : {std::size_t(0), std::size_t(2)}) {
            std::vector<std::size_t> at(n, 1);
            at[g] = p;
            add(at);
        }
    add(std::vector<std::size_t>(n, 0));
    add(std::vector<std::size_t>(n, 2));
    return grid;
}

}  // namespace

std::size_t validationGridPositions(std::size_t gainPots, ValidationMode mode) { return gridOf(gainPots, mode).size(); }

namespace {

ValidationResult validate(const AmpDef& def, const std::vector<std::string>& knobGainNames, ValidationMode mode, const std::function<bool()>& stop) {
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
        bench = std::make_unique<Bench>(def, stop);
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
    // The grid's other knobs: the tone knobs (bass, middle, treble) and every master at 0.5, the rest at their defaults.
    std::vector<double> base = bench->knobs();
    for (std::size_t k = 0; k < def.preamp.knobs.size(); ++k) {
        const std::string& n = def.preamp.knobs[k].name;
        if (std::find(gains.begin(), gains.end(), k) == gains.end() &&
            (n == "bass" || n == "middle" || n == "treble" || n.find("master") != std::string::npos))
            base[k] = 0.5;
    }
    const std::vector<double> defaults = bench->knobs();

    const std::size_t nProbes = amp.pre().probeCount();
    auto clearProbes = [&] { for (std::size_t i = 0; i < nProbes; ++i) (void)amp.pre().takeProbePeak(i); };
    auto readProbes = [&] {
        std::vector<double> v;
        for (std::size_t i = 0; i < nProbes; ++i) v.push_back(amp.pre().takeProbePeak(i));
        return v;
    };

    // 2 s of silence: the largest speaker volts in the last second (the first holds the power-up, a knob move or a kick) and in its two
    // halves (`before`: 1 to 1.5 s, `last`: 1.5 to 2 s), the largest output through the chain's output path at trim 0 (volts / 100, the
    // cab filter) in the last second, and each probe's swing in the last 0.5 s.
    struct Silence { double peak = 0, before = 0, last = 0, out = 0; std::vector<double> probes; };
    auto silence = [&] {
        Silence s;
        const std::size_t n = std::size_t(kSilenceSeconds * kHostFs);
        for (std::size_t i = 0; i < n; ++i) {
            if (i == 3 * n / 4) clearProbes();
            const double o = bench->stepOut(0.0), v = bench->lastVolts();
            if (i < n / 2) continue;
            s.peak = std::max(s.peak, std::abs(v));
            s.out = std::max(s.out, std::abs(o));
            double& half = i < 3 * n / 4 ? s.before : s.last;
            half = std::max(half, std::abs(v));
        }
        s.probes = readProbes();
        return s;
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

    // 1. Silence at the default knobs: the amp's own noise (hum) at the setting the trim is for; the plates' idle.
    auto f0 = failuresByStage(amp);
    const Silence quiet = silence();
    countFailures(f0, "with no input");
    const double rail = amp.power().railX();
    for (auto& p : plates) p.idle = amp.pre().solver(p.stage).voltage(p.node);

    // 2. The level at the reference input (the loudness test's signal and measure).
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

    // 3. The probes' full scales from a hot signal at the default knobs (as the [.calibrate] test and gen_circuits.py --calibrate): the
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

    // 4. The hot signal at every grid position (see ValidationMode).
    for (const auto& at : gridOf(gains.size(), mode)) {
        std::vector<double> k = base;
        for (std::size_t g = 0; g < gains.size(); ++g) k[gains[g]] = kGridPositions[at[g]];
        f0 = failuresByStage(amp);
        bench->ramp(k, hot);
        for (std::size_t i = 0, n = std::size_t(kGridSeconds * kHostFs); i < n; ++i) bench->step(hot());
        countFailures(f0, "with " + describe(k) + " at " + fmt(kHotVolts) + " V");
        ++r.gridPositions;
    }

    // 5. A kick, then silence, with every gain pot at 0.8: the hot signal goes on through the knob move and kKickSeconds more, then 2 s of
    // nothing. An unstable loop that the power-up alone does not start is started here; what is left must die away.
    std::vector<double> loud = base;
    for (std::size_t g : gains) loud[g] = kGridPositions[std::size(kGridPositions) - 1];
    // (Both modes end their grid with every gain pot at 0.8, so this ramp is short in both.)
    f0 = failuresByStage(amp);
    bench->ramp(loud, hot);
    for (std::size_t i = 0, n = std::size_t(kKickSeconds * kHostFs); i < n; ++i) bench->step(hot());
    const Silence kicked = silence();
    countFailures(f0, "with no input");

    // The reasons.
    if (!bench->finite()) r.reasons.push_back("the output is not a number: the circuit does not solve");
    for (std::size_t i = 0; i < failures.size(); ++i)
        if (failures[i].count > 0)
            r.reasons.push_back(stageName(i) + " does not solve " + failures[i].where + " (" +
                                std::to_string(failures[i].count) + " failed samples): try a cold stage or fewer stages");
    // The first stage (in signal order) that swings with no input as much as a tenth of its swing with the hot signal.
    auto squealer = [&](const Silence& s) {
        for (std::size_t i = 0; i < def.probes.size() && i < s.probes.size() && i < hotProbes.size(); ++i)
            if (s.probes[i] > 1e-3 && s.probes[i] > 0.1 * hotProbes[i]) {
                std::string where = "stage " + def.probes[i].label;
                for (const auto& p : plates)
                    if (p.label.rfind(def.probes[i].label + " (", 0) == 0) where = "stage " + p.label;
                return where;
            }
        return std::string("the amp");
    };
    if (quiet.peak > kSilenceFloorVolts)
        r.reasons.push_back(squealer(quiet) + " squeals with no input at the default knobs (" + fmt(quiet.peak) +
                            " V at the speaker, the limit is " + fmt(kSilenceFloorVolts) + " V): try a cold stage or fewer stages");
    if (kicked.last > kSilenceFloorVolts && kicked.last > kHoldRatio * kicked.before)
        r.reasons.push_back(squealer(kicked) + " squeals after a note with " + describe(loud) + " (" + fmt(kicked.last) +
                            " V at the speaker 2 s later, and not dying away): try a cold stage or fewer stages");
    // Too quiet: the trim it needs is over the backstop, or it would lift the amp's hum over the floor.
    const double trimmedHum = quiet.out * std::pow(10.0, std::min(r.outputDb, 200.0) / 20.0);
    // The reason says which of the two limits it is over.
    if (r.outputDb > kMaxOutputDb || trimmedHum > kTrimmedHumFloor) {
        std::string why;
        if (trimmedHum > kTrimmedHumFloor)
            why = "its hum would play at " + fmt(trimmedHum) + " of full scale once levelled, over the limit of " + fmt(kTrimmedHumFloor);
        if (r.outputDb > kMaxOutputDb)
            why += (why.empty() ? "" : "; ") + std::string("it needs ") + fmt(r.outputDb) + " dB of level, over the limit of " +
                   fmt(kMaxOutputDb) + " dB";
        r.reasons.push_back("too quiet for its hum: use a hotter gain stage or a long-tail inverter (" + why + ")");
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

}  // namespace

ValidationResult validateAmp(const AmpDef& def, const std::vector<std::string>& knobGainNames, ValidationMode mode, const std::function<bool()>& stop) {
    if (stop && stop()) {
        ValidationResult r;
        r.stopped = true;
        r.reasons = {"the check was stopped"};
        return r;
    }
    try {
        return validate(def, knobGainNames, mode, stop);
    } catch (const Stopped&) {
        ValidationResult r;
        r.stopped = true;
        r.reasons = {"the check was stopped"};
        return r;
    }
}

void applyValidation(AmpDef& def, const ValidationResult& result) {
    def.outputDb = result.outputDb;
    for (std::size_t i = 0; i < def.probes.size() && i < result.probeFullScales.size(); ++i) def.probes[i].fullScale = result.probeFullScales[i];
}

}  // namespace sas
