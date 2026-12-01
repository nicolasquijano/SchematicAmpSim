// Finds, for every amp with alternative output tubes, the bias_scale that gives the alternative tube the
// same idle dissipation fraction as the stock one:  idle_alt = idle_stock * pmax_alt / pmax_stock.
//   sas_bias_cal            prints one line per (amp, tube): the scale to put in amp.json "power.tubes"
// The idle current is the average plate current of one tube with no signal, read the way the plugin
// shows it (PowerAmp::idleMilliamps).
//   sas_bias_cal --block <power id> [<pi id>]            the same for a power block of the amp builder's catalogue (blocks/power/<id>),
//                                                         built into input/high > gain/normal > stack/marshall > master/volume > pi > it
//   sas_bias_cal --block-stock <power id> <idle mA>       the factor to put on the block's VBIAS so its stock tube idles at that current
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "sas/amp_builder.h"
#include "sas/condition.h"
#include "sas/embedded_amps.h"
#include "sas/poweramp.h"

namespace {

constexpr double kFs = 48000.0;

double idleMa(const sas::AmpDef& def, int tube, double biasScale) {
    sas::AmpDef d = def;
    d.power.tubes[std::size_t(tube)].biasScale = biasScale;
    sas::PowerAmp pa(sas::applyCondition(d, {tube, 0, 0}), kFs);
    for (std::size_t i = 0, n = std::size_t(1.8 * kFs); i < n; ++i) pa.process(0.0);
    return pa.idleMilliamps();
}

// The stock tube with its bias source scaled: applyCondition scales the source only for an alternative tube (index > 0), so the stock
// tube goes in again as the last entry with that scale.
double idleMaStock(const sas::AmpDef& def, double biasScale) {
    sas::AmpDef d = def;
    d.power.tubes.push_back(d.power.tubes.front());
    return idleMa(d, int(d.power.tubes.size()) - 1, biasScale);
}

// The alternatives of def.power.tubes, each with the scale that gives it the stock tube's idle dissipation fraction.
void fitAlternatives(const std::string& id, const sas::AmpDef& def) {
    const double stock = idleMa(def, 0, 1.0);
    std::printf("%s: stock %s idle %.2f mA (%.1f W rating)\n", id.c_str(), def.power.tubes[0].name.c_str(), stock, def.power.tubes[0].pmaxW);
    for (std::size_t k = 1; k < def.power.tubes.size(); ++k) {
        const double target = stock * def.power.tubes[k].pmaxW / def.power.tubes[0].pmaxW;
        // Bisection on the scale (a larger scale is a colder bias).
        double lo = 0.4, hi = 2.0;
        for (int it = 0; it < 14; ++it) {
            const double mid = 0.5 * (lo + hi);
            (idleMa(def, int(k), mid) > target ? lo : hi) = mid;
        }
        const double s = 0.5 * (lo + hi);
        std::printf("  %-6s target %.2f mA  bias_scale %.4f  (idle there %.2f mA)\n", def.power.tubes[k].name.c_str(), target, s, idleMa(def, int(k), s));
    }
}

// A power block of the catalogue in a small built amp (its bias_scale entries reset to 1, so the fit starts from the bare netlist).
sas::AmpDef blockAmp(const std::string& power, const std::string& pi) {
    const sas::BlockCatalogue& cat = sas::embeddedBlocks();
    sas::AmpRecipe r;
    r.id = "6f1c2d4e-0000-4000-8000-0000000000bc";
    r.name = "Bias of " + power;
    const std::pair<const char*, std::string> blocks[] = {{"input", "high"}, {"gain", "normal"}, {"stack", "marshall"}, {"master", "volume"}, {"pi", pi}, {"power", power}};
    int n = 1;
    for (const auto& [kind, id] : blocks) {
        const sas::BlockVariantDef* v = cat.find(kind, id, 0);
        if (!v) {
            std::fprintf(stderr, "the catalogue has no %s/%s\n", kind, id.c_str());
            std::exit(1);
        }
        r.blocks.push_back({"B" + std::to_string(n++), kind, id, v->version});
    }
    const sas::AmpBuildResult b = sas::buildAmp(r, cat);
    if (!b.ok) {
        std::fprintf(stderr, "%s: %s\n", power.c_str(), b.error.c_str());
        std::exit(1);
    }
    sas::AmpDef def = sas::loadBuiltAmp(b);
    for (auto& t : def.power.tubes) t.biasScale = 1.0;
    return def;
}

}  // namespace

int main(int argc, char** argv) {
    // sas_bias_cal --stock <amp id> <idle mA>: the factor to put on the bias source of the netlist so that the stock tube idles at that current (a new amp).
    if (argc >= 4 && std::string(argv[1]) == "--stock") {
        const sas::AmpDef def = sas::loadEmbeddedAmp(argv[2]);
        const double target = std::atof(argv[3]);
        double lo = 0.4, hi = 3.0;
        for (int it = 0; it < 16; ++it) {
            const double mid = 0.5 * (lo + hi);
            (idleMaStock(def, mid) > target ? lo : hi) = mid;
        }
        const double s = 0.5 * (lo + hi);
        std::printf("%s: bias factor %.4f gives %.2f mA (stock %.2f mA at 1.0)\n", argv[2], s, idleMaStock(def, s), idleMa(def, 0, 1.0));
        return 0;
    }
    if (argc >= 3 && std::string(argv[1]) == "--block") {
        const sas::AmpDef def = blockAmp(argv[2], argc >= 4 ? argv[3] : "longtail");
        if (!def.power.bias.adjustable()) std::printf("%s: cathode bias, idle %.2f mA (no bias source to scale)\n", argv[2], idleMa(def, 0, 1.0));
        else fitAlternatives(argv[2], def);
        return 0;
    }
    if (argc >= 4 && std::string(argv[1]) == "--block-stock") {
        const sas::AmpDef def = blockAmp(argv[2], "longtail");
        const double target = std::atof(argv[3]);
        double lo = 0.4, hi = 3.0;
        for (int it = 0; it < 16; ++it) {
            const double mid = 0.5 * (lo + hi);
            (idleMaStock(def, mid) > target ? lo : hi) = mid;
        }
        const double s = 0.5 * (lo + hi);
        std::printf("%s: bias factor %.4f gives %.2f mA (stock %.2f mA at 1.0)\n", argv[2], s, idleMaStock(def, s), idleMa(def, 0, 1.0));
        return 0;
    }
    for (const auto& id : sas::embeddedAmpIds()) {
        const sas::AmpDef def = sas::loadEmbeddedAmp(id);
        if (def.power.tubes.size() < 2 || !def.power.bias.adjustable()) continue;
        fitAlternatives(id, def);
    }
    return 0;
}
