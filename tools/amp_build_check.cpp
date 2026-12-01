// Builds an amp from a recipe of catalogue blocks (blocks/) and plays it: the build result, the stages, what each solver costs, the
// plates' DC and a 0.5 s run at 48 kHz of a 0.1 V 220 Hz sine (Newton failures, output level). For trying block combinations by hand.
//   sas_amp_build_check <recipe.json>
//   sas_amp_build_check <recipe.json> --svg <dir>   writes the amp's Circuit page drawings (buildDrawings) to <dir> and stops
// recipe.json: {"name": "My amp", "blocks": [{"instance": "I1", "kind": "input", "variant": "high"}, {"instance": "G1", "kind": "gain",
// "variant": "normal", "version": 1}, ...]} (version left out = the latest). A simple reader for now; the .sasamp format comes later.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "sas/amp.h"
#include "sas/amp_builder.h"
#include "sas/netlist.h"

namespace {
constexpr double kFs = 48000.0, kPi = 3.14159265358979323846;

sas::AmpRecipe readRecipe(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    const auto j = nlohmann::json::parse(ss.str());
    sas::AmpRecipe r;
    r.id = j.value("id", std::string("00000000-0000-4000-8000-000000000000"));
    r.name = j.value("name", std::string("Build check"));
    r.colour = j.value("colour", std::string("#c08040"));
    for (const auto& b : j.at("blocks")) {
        sas::BlockInstance inst;
        inst.instance = b.at("instance").get<std::string>();
        inst.kind = b.at("kind").get<std::string>();
        inst.variant = b.at("variant").get<std::string>();
        inst.version = b.value("version", 0);
        if (inst.version == 0) {
            const auto* v = sas::embeddedBlocks().find(inst.kind, inst.variant, 0);
            inst.version = v ? v->version : 1;
        }
        r.blocks.push_back(inst);
    }
    r.nextInstance = int(r.blocks.size()) + 1;
    return r;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 && !(argc == 4 && std::string(argv[2]) == "--svg")) {
        std::fprintf(stderr, "usage: sas_amp_build_check <recipe.json> [--svg <dir>]\n"
                             "  --svg <dir>: only write the amp's drawings, <dir>/circuit.svg and <dir>/circuit_power.svg\n");
        return 2;
    }
    sas::AmpRecipe recipe;
    try {
        recipe = readRecipe(argv[1]);
    } catch (const std::exception& e) {
        std::printf("recipe: error: %s\n", e.what());
        return 2;
    }
    if (argc == 4) {
        const sas::AmpDrawings d = sas::buildDrawings(recipe, sas::embeddedBlocks());
        for (const auto& [file, text] : {std::pair<std::string, const std::string*>{"/circuit.svg", &d.preampSvg}, {"/circuit_power.svg", &d.powerSvg}}) {
            std::ofstream(std::string(argv[3]) + file, std::ios::binary) << *text;
            std::printf("%s%s: %zu bytes\n", argv[3], file.c_str(), text->size());
        }
        return 0;
    }
    const sas::AmpBuildResult result = sas::buildAmp(recipe, sas::embeddedBlocks());
    if (!result.ok) {
        std::printf("build: error: %s\n", result.error.c_str());
        return 1;
    }
    const sas::AmpDef def = sas::loadBuiltAmp(result);
    std::printf("build: ok (%zu blocks, %zu parts)\n", recipe.blocks.size(), result.partNames.size());

    sas::FullAmp amp(def, kFs);
    std::vector<double> knobs;
    for (const auto& k : def.preamp.knobs) knobs.push_back(k.def);
    amp.setKnobs(knobs, def.power.presenceDefault);
    auto& pre = amp.pre();
    const std::size_t ns = pre.stageCount();
    std::printf("stages: %zu preamp + the power amp\n", ns);

    // The probes' nodes (the gain stages' plates and the preamp output), in whichever stage has the node: mean and swing over the second half.
    struct Probe { std::string label, node; std::size_t stage; sas::Node id; double sum = 0, lo = 1e30, hi = -1e30; };
    std::vector<Probe> probes;
    {
        std::vector<sas::ParsedNetlist> nets;
        nets.push_back(sas::parseNetlist(def.preamp.netlistText, "main"));
        for (const auto& sd : def.preamp.stages) nets.push_back(sas::parseNetlist(sd.netlistText, "stage"));
        for (const auto& p : def.probes)
            for (std::size_t k = 0; k < nets.size() && k < ns; ++k)
                if (nets[k].nodes.count(p.node)) {
                    probes.push_back({p.label, p.node, k, nets[k].node(p.node)});
                    break;
                }
    }

    const std::size_t count = std::size_t(kFs * 0.5), half = count / 2;
    std::vector<std::uint64_t> it0(ns, 0);
    std::uint64_t pit0 = 0;
    double peak = 0.0, sum2 = 0.0;
    bool finite = true;
    for (std::size_t i = 0; i < count; ++i) {
        if (i == half) {
            for (std::size_t k = 0; k < ns; ++k) it0[k] = pre.solver(k).newtonIterations;
            pit0 = amp.power().solver().newtonIterations;
        }
        const double out = amp.process(0.1 * std::sin(2.0 * kPi * 220.0 * double(i) / kFs));
        finite = finite && std::isfinite(out);
        if (i >= half) {
            peak = std::max(peak, std::abs(out));
            sum2 += out * out;
            for (auto& p : probes) {
                const double v = pre.solver(p.stage).voltage(p.id);
                p.sum += v;
                p.lo = std::min(p.lo, v);
                p.hi = std::max(p.hi, v);
            }
        }
    }
    const double measured = double(count - half);
    std::printf("cost (second half of the run):\n  %-10s %5s %5s %8s\n", "solver", "nodes", "ports", "it/samp");
    for (std::size_t k = 0; k < ns; ++k) {
        const auto& s = pre.solver(k);
        std::printf("  preamp %-3zu %5zu %5zu %8.2f\n", k + 1, s.nodeCount(), s.portCount(), double(s.newtonIterations - it0[k]) / measured);
    }
    const auto& ps = amp.power().solver();
    std::printf("  power      %5zu %5zu %8.2f\n", ps.nodeCount(), ps.portCount(), double(ps.newtonIterations - pit0) / measured);

    for (std::size_t i = 0; i < probes.size(); ++i)
        std::printf("probe %-4s %-10s stage %zu: %8.2f V (mean), %8.2f V swing\n", probes[i].label.c_str(), probes[i].node.c_str(), probes[i].stage + 1,
                    probes[i].sum / measured, probes[i].hi - probes[i].lo);

    const std::uint64_t failures = amp.newtonFailures();
    const double rms = std::sqrt(sum2 / measured);
    std::printf("run: 0.5 s at 48 kHz, 0.1 V sine: newton failures %llu, output peak %.3f V, rms %.3f V%s\n", (unsigned long long)failures, peak, rms,
                finite ? "" : " (NOT FINITE)");
    const bool pass = failures == 0 && finite && peak > 0.0;
    std::printf("validation: %s\n", pass ? "pass" : "FAIL");
    return pass ? 0 : 1;
}
