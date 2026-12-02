#include "sas/amp_blocks.h"

#include <algorithm>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "sas/embedded_blocks.h"

namespace sas {

using nlohmann::json;

namespace {

[[noreturn]] void fail(const std::string& folder, const std::string& what) {
    throw std::runtime_error("block.json: " + folder + ": " + what);
}

const json& need(const json& j, const char* key, const std::string& folder) {
    if (!j.contains(key)) fail(folder, std::string("missing key '") + key + "'");
    return j.at(key);
}

std::string str(const json& j, const char* key, const std::string& folder) {
    const json& v = need(j, key, folder);
    if (!v.is_string()) fail(folder, std::string("'") + key + "' must be a string");
    return v.get<std::string>();
}

std::string readFile(const std::map<std::string, std::string>& files, const std::string& name, const std::string& folder) {
    const auto f = files.find(name);
    if (f == files.end()) fail(folder, "has no file '" + name + "'");
    return f->second;
}

}  // namespace

BlockVariantDef loadBlockVariant(const std::string& folder, const std::map<std::string, std::string>& files) {
    BlockVariantDef v;
    const auto slash = folder.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= folder.size()) fail(folder, "folder must be <kind>/<id>");
    v.kind = folder.substr(0, slash);
    v.id = folder.substr(slash + 1);
    const auto at = v.id.find('@');
    if (at != std::string::npos) v.id.resize(at);

    json j;
    try {
        j = json::parse(readFile(files, "block.json", folder));
    } catch (const json::parse_error& e) {
        fail(folder, e.what());
    }
    v.label = str(j, "label", folder);
    v.in = str(j, "in", folder);
    v.out = str(j, "out", folder);
    if (j.contains("version")) {
        if (!j.at("version").is_number_integer()) fail(folder, "'version' must be an integer");
        v.version = j.at("version").get<int>();
    }
    for (const auto& k : need(j, "knobs", folder)) {
        if (!k.is_string()) fail(folder, "'knobs' must be a list of roles");
        v.knobs.push_back({k.get<std::string>()});
    }
    if (j.contains("supply_ma")) {
        if (!j.at("supply_ma").is_number()) fail(folder, "'supply_ma' must be a number");
        v.supplyMilliamps = j.at("supply_ma").get<double>();
    }
    v.fragment = readFile(files, "fragment.net", folder);
    v.tileSvg = readFile(files, "tile.svg", folder);
    if (j.contains("input_load")) {
        const std::string loadName = str(j, "input_load", folder);
        if (!loadName.empty()) v.inputLoad = readFile(files, loadName, folder);
    }
    return v;
}

const BlockVariantDef* BlockCatalogue::find(const std::string& kind, const std::string& id, int version) const {
    const BlockVariantDef* best = nullptr;
    for (const auto& v : all_) {
        if (v.kind != kind || v.id != id) continue;
        if (version != 0) {
            if (v.version == version) return &v;
        } else if (!best || v.version > best->version) {
            best = &v;
        }
    }
    return best;
}

std::vector<const BlockVariantDef*> BlockCatalogue::variants(const std::string& kind) const {
    std::vector<const BlockVariantDef*> out;
    for (const auto& v : all_) {
        if (v.kind != kind) continue;
        if (find(kind, v.id, 0) == &v) out.push_back(&v);
    }
    std::sort(out.begin(), out.end(), [](const BlockVariantDef* a, const BlockVariantDef* b) { return a->id < b->id; });
    return out;
}

void BlockCatalogue::add(BlockVariantDef v) {
    // A (kind, id, version) names one block for good: recipes in projects and in My amps refer to it. A second one would make find()
    // depend on the order of the folders.
    for (const auto& have : all_)
        if (have.kind == v.kind && have.id == v.id && have.version == v.version)
            throw std::runtime_error("block catalogue: " + v.kind + "/" + v.id + " version " + std::to_string(v.version) + " is there twice");
    all_.push_back(std::move(v));
}

const BlockCatalogue& embeddedBlocks() {
    static const BlockCatalogue catalogue = [] {
        BlockCatalogue c;
        for (const auto& [folder, files] : embeddedBlockFiles()) c.add(loadBlockVariant(folder, files));
        return c;
    }();
    return catalogue;
}

}  // namespace sas
