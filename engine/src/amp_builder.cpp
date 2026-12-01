#include "sas/amp_builder.h"

#include <cctype>
#include <cstdio>
#include <set>
#include <sstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "sas/netlist.h"

namespace sas {

using ojson = nlohmann::ordered_json;

namespace {

struct BuildError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

const char* const kGainSlots[] = {"volume", "volume2", "clean_gain"};
constexpr double kRailVolts = 450.0;
constexpr double kRailOhms = 100.0;  // the source resistance of the whole preamp's rail; a stage gets it scaled by total / stage current

bool isPreampKind(const std::string& k) {
    return k == "input" || k == "gain" || k == "follower" || k == "stack" || k == "master";
}
bool isPowerKind(const std::string& k) { return k == "pi" || k == "power"; }
bool isPreampRole(const std::string& r) {
    return r == "gain" || r == "bass" || r == "middle" || r == "treble" || r == "master";
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

std::vector<std::string> tokens(const std::string& line) {
    std::istringstream is(line);
    std::vector<std::string> out;
    for (std::string t; is >> t;) out.push_back(t);
    return out;
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream is(text);
    for (std::string l; std::getline(is, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(l);
    }
    return out;
}

bool isComment(const std::string& line) {
    const auto t = line.find_first_not_of(" \t");
    return t == std::string::npos || line[t] == '*' || line[t] == ';';
}

// One block of the recipe as it goes into a netlist.
struct Block {
    const BlockInstance* inst = nullptr;
    const BlockVariantDef* def = nullptr;
    std::string name;           // "G2 (gain/normal v1)", for errors
    std::string inNode, outNode;  // the nodes its ports are joined at
    std::string body;           // the fragment, renamed, without comments
    std::vector<ojson> knobs;   // its *@knob lines
    std::vector<ojson> power;   // its *@power lines
};

// `$name` -> `<prefix>name` (parts and the block's own nodes).
std::string prefixFragment(const std::string& text, const std::string& prefix) {
    std::string out;
    out.reserve(text.size() + 64);
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool placeholder = text[i] == '$' && i + 1 < text.size() && (std::isalnum(static_cast<unsigned char>(text[i + 1])) || text[i + 1] == '_');
        if (placeholder) out += prefix;
        else out += text[i];
    }
    return out;
}

// Renames the port tokens of a prefixed fragment to the nodes they are joined at, splitting off the *@ directives. Plain comments are dropped.
std::string renamePorts(const std::string& text, const std::map<std::string, std::string>& ports, Block* directivesOf) {
    std::string out;
    for (const auto& line : lines(text)) {
        const auto start = line.find_first_not_of(" \t");
        if (start != std::string::npos && line.compare(start, 2, "*@") == 0) {
            if (!directivesOf) continue;
            const std::string rest = line.substr(start + 2);
            const auto sp = rest.find(' ');
            const std::string key = rest.substr(0, sp);
            ojson payload;
            try {
                payload = ojson::parse(sp == std::string::npos ? std::string() : rest.substr(sp + 1));
            } catch (const std::exception& e) {
                throw BuildError("block " + directivesOf->name + ": the *@" + key + " line is not JSON (" + e.what() + ")");
            }
            if (!payload.is_object()) throw BuildError("block " + directivesOf->name + ": the *@" + key + " line must hold a JSON object");
            if (key == "knob") directivesOf->knobs.push_back(std::move(payload));
            else if (key == "power") directivesOf->power.push_back(std::move(payload));
            else throw BuildError("block " + directivesOf->name + ": unknown directive *@" + key);
            continue;
        }
        if (isComment(line)) continue;
        auto t = tokens(line);
        if (t[0] != ".param")
            for (std::size_t i = 1; i < t.size(); ++i) {
                const auto p = ports.find(t[i]);
                if (p != ports.end()) t[i] = p->second;
            }
        std::string l = line.substr(0, start);
        for (std::size_t i = 0; i < t.size(); ++i) l += (i ? " " : "") + t[i];
        out += l + "\n";
    }
    return out;
}

// The node tokens of a netlist line (by element letter), or none for directives and coupling lines.
std::vector<std::size_t> nodePositions(const std::vector<std::string>& t) {
    if (t.empty() || t[0].size() != 1) return {};
    switch (t[0][0]) {
        case 'R': case 'C': case 'D': return {2, 3};
        case 'T': case 'Q': case 'N': case 'G': return {2, 3, 4};
        case 'P': case 'O': case 'U': case 'A': return {2, 3, 4, 5};
        case 'V': case 'S': case 'I': return {2};
        case 'W': return {1, 2};
        default: return {};
    }
}

// Literal names the pi and power blocks may share (the power section is one netlist): the transformer's feedback tap, the inverter's
// second output, the HT node, and the supply sources.
const std::set<std::string> kPowerSharedNodes{"a", "bk", "db"};
const std::set<std::string> kPowerSharedParts{"VHT", "VBIAS"};

// Every part and node of a fragment (or input load) must carry the block's `$` prefix, be one of its ports, ground or the rail;
// a pi / power block may also use the shared names above. A forgotten `$` would silently join two blocks' nodes.
void checkNames(const std::string& text, const Block& b, const char* what) {
    const std::string prefix = b.inst->instance + "_";
    const bool powerSection = isPowerKind(b.def->kind);
    for (const auto& line : lines(text)) {
        if (isComment(line)) continue;
        const auto t = tokens(prefixFragment(line, prefix));
        auto own = [&](const std::string& s) { return s.rfind(prefix, 0) == 0; };
        auto fail = [&](const std::string& kind, const std::string& name) {
            throw BuildError("block " + b.name + ": " + what + " line '" + line.substr(line.find_first_not_of(" \t")) + "': " + kind + " '" + name +
                             "' has no $ placeholder (only the ports '" + b.def->in + "' / '" + b.def->out + "', '0' and 'x' are written as they are" +
                             (powerSection ? ", and in the power section a, bk, db, VHT, VBIAS)" : ")"));
        };
        const bool element = t[0] == ".xfmr" || (t[0].size() == 1 && t[0] != "W" && t[0] != "K" && std::isupper(static_cast<unsigned char>(t[0][0])));
        if (element && t.size() >= 2 && !own(t[1]) && !(powerSection && kPowerSharedParts.count(t[1]))) fail("part", t[1]);
        for (std::size_t i : nodePositions(t)) {
            if (i >= t.size()) break;
            const std::string& n = t[i];
            if (own(n) || n == b.def->in || n == b.def->out || n == "0" || n == "gnd" || n == "x") continue;
            if (powerSection && kPowerSharedNodes.count(n)) continue;
            fail("node", n);
        }
    }
}

// Gives every block its in / out nodes (block n's out is block n+1's in) and its renamed fragment.
void joinBlocks(std::vector<Block>& pre, std::vector<Block>& power) {
    auto junction = [](const Block& b) { return b.inst->instance + "_" + b.def->in; };
    for (std::size_t i = 0; i < pre.size(); ++i) {
        pre[i].inNode = i == 0 ? "in" : junction(pre[i]);
        pre[i].outNode = i + 1 == pre.size() ? "y" : junction(pre[i + 1]);
    }
    for (std::size_t i = 0; i < power.size(); ++i) {
        power[i].inNode = i == 0 ? "pin" : junction(power[i]);
        power[i].outNode = i + 1 == power.size() ? power[i].def->out : junction(power[i + 1]);
    }
    for (auto* list : {&pre, &power})
        for (auto& b : *list) {
            checkNames(b.def->fragment, b, "fragment");
            checkNames(b.def->inputLoad, b, "input load");
            const std::map<std::string, std::string> ports{{b.def->in, b.inNode}, {b.def->out, b.outNode}};
            b.body = renamePorts(prefixFragment(b.def->fragment, b.inst->instance + "_"), ports, &b);
        }
}

// The linear load `next` puts on `node`, for the netlist before a cut.
std::string inputLoadAt(const Block& next, const std::string& node) {
    if (next.def->inputLoad.empty()) return {};
    return renamePorts(prefixFragment(next.def->inputLoad, next.inst->instance + "_"), {{next.def->in, node}}, nullptr);
}

// Preamp blocks in stages: a cut after every gain block (none when monolithic, none after the last block).
std::vector<std::vector<std::size_t>> groupStages(const std::vector<Block>& pre, bool monolithic) {
    std::vector<std::vector<std::size_t>> stages(1);
    for (std::size_t i = 0; i < pre.size(); ++i) {
        stages.back().push_back(i);
        if (!monolithic && pre[i].def->kind == "gain" && i + 1 < pre.size()) stages.emplace_back();
    }
    return stages;
}

// The rail of one stage: the whole preamp's 100 ohm source scaled by total / stage current, so that the stage sags as it does in the whole.
std::string writeSupply(double stageMa, double totalMa) {
    const double ohms = stageMa > 0.0 && totalMa > 0.0 ? kRailOhms * totalMa / stageMa : kRailOhms;
    return "V VRAIL x " + num(ohms) + " " + num(kRailVolts) + "\n";
}

// The guitar behind its source resistance and the optional pickup / cable networks, as in the factory amps.
const char* const kInputSection =
    "I VIN gin 1\n"
    "R RSRC gin in 7k\n"
    "R RPU1 gin pkb1 1e12\n"
    ".xfmr LPU1 L=2.5\n"
    "  W pkb1 in 1 pu\n"
    ".end\n"
    "R RPU2 gin pkb2 1e12\n"
    ".xfmr LPU2 L=5\n"
    "  W pkb2 in 1 pu\n"
    ".end\n"
    "C CPU gin in 110p\n"
    "R RPL gin in 1e12\n"
    "R SWK1 in pkk1 1e12\n"
    "C CCAB1 pkk1 0 200p\n"
    "R SWK2 in pkk2 1e12\n"
    "C CCAB2 pkk2 0 400p\n"
    "R SWK4 in pkk4 1e12\n"
    "C CCAB4 pkk4 0 800p\n";

// Element names of a netlist text, and which of them are resistors or capacitors.
void elementNames(const std::string& text, std::vector<std::string>& all, std::vector<std::string>* rc) {
    for (const auto& line : lines(text)) {
        if (isComment(line)) continue;
        const auto t = tokens(line);
        if (t.size() < 2) continue;
        if (t[0] == ".xfmr") {
            all.push_back(t[1]);
        } else if (t[0].size() == 1 && std::isupper(static_cast<unsigned char>(t[0][0])) && t[0] != "W" && t[0] != "K") {
            all.push_back(t[1]);
            if (rc && (t[0] == "R" || t[0] == "C")) rc->push_back(t[1]);
        }
    }
}

std::string plateNode(const Block& b) {
    for (const auto& line : lines(b.body)) {
        const auto t = tokens(line);
        if (t.size() >= 5 && t[0] == "T") return t[3];
    }
    return {};
}

ojson liteDefaults() {
    const LiteParams l;
    ojson sag = ojson::array();
    for (const auto& [a, b] : l.sagTable) sag.push_back({a, b});
    return ojson{{"base_gain_db", l.baseGainDb}, {"high_pass_hz", l.highPassHz}, {"shelf_hz", l.shelfHz}, {"presence_db", l.presenceDb},
                 {"sag_table", sag}, {"rail_x_idle", l.railXIdle}, {"rail_sag_fraction", l.railSagFraction},
                 {"ceiling_light", l.ceilingLight}, {"ceiling_heavy", l.ceilingHeavy}, {"ceiling_decay", l.ceilingDecay},
                 {"knee", l.knee}, {"sag_attack_s", l.sagAttackS}, {"sag_release_s", l.sagReleaseS}};
}

bool isColour(const std::string& c) {
    if (c.size() != 7 || c[0] != '#') return false;
    for (std::size_t i = 1; i < 7; ++i)
        if (!std::isxdigit(static_cast<unsigned char>(c[i]))) return false;
    return true;
}

// amp.json: knobs on the plugin's slots, probes, the stages and their links, the power amp from the *@power lines.
std::string writeAmpJson(const AmpRecipe& recipe, const std::vector<Block>& pre, const std::vector<Block>& power,
                         const std::vector<std::vector<std::size_t>>& stages) {
    std::size_t gains = 0;
    for (const auto* list : {&pre, &power})
        for (const auto& b : *list)
            for (const auto& k : b.def->knobs) gains += k.role == "gain";
    if (gains > 3)
        throw BuildError("the amp has " + std::to_string(gains) + " gain pots: at most three (they play on the volume, volume2 and clean_gain knobs)");

    ojson ui = ojson::array(), knobs = ojson::array(), presence, params = ojson::object();
    std::set<std::string> roles;
    std::size_t gain = 0;
    for (const auto* list : {&pre, &power})
        for (const auto& b : *list) {
            for (const auto& k : b.knobs) {
                const std::string role = k.value("role", "");
                bool listed = false;
                for (const auto& r : b.def->knobs) listed = listed || r.role == role;
                if (!listed) throw BuildError("block " + b.name + ": a *@knob line has role '" + role + "', which the block does not list");
            }
            for (const auto& kd : b.def->knobs) {
                const std::string& role = kd.role;
                const ojson* line = nullptr;
                for (const auto& k : b.knobs)
                    if (k.value("role", "") == role) line = &k;
                if (!line) throw BuildError("block " + b.name + ": knob '" + role + "' has no *@knob line");
                if (role != "gain" && !roles.insert(role).second) throw BuildError("block " + b.name + ": the amp already has a " + role + " knob");
                const double def = line->value("default", 0.5);
                if (role == "presence") {
                    if (!isPowerKind(b.def->kind)) throw BuildError("block " + b.name + ": presence belongs to the power amp (a pi or power block)");
                    presence = *line;
                    presence.erase("role");
                    if (!presence.contains("min_ohms")) presence["min_ohms"] = 50;
                    if (!presence.contains("default")) presence["default"] = def;
                    ui.push_back({{"param", "presence"}, {"label", "PRESENCE"}, {"group", "OUTPUT"}});
                    params["presence"] = def * 10.0;
                    continue;
                }
                if (!isPreampRole(role)) throw BuildError("block " + b.name + ": unknown knob role '" + role + "'");
                if (!isPreampKind(b.def->kind)) throw BuildError("block " + b.name + ": a " + role + " knob belongs to a preamp block");
                if (!line->contains("pot") || !line->at("pot").is_object()) throw BuildError("block " + b.name + ": the *@knob line of '" + role + "' has no \"pot\"");
                std::string slot = role, label, group;
                if (role == "gain") {
                    slot = kGainSlots[gain++];
                    label = gains > 1 ? "GAIN " + std::to_string(gain) : "GAIN";
                    group = "GAIN";
                } else {
                    for (char c : role) label += char(std::toupper(static_cast<unsigned char>(c)));
                    group = role == "master" ? "OUTPUT" : "TONE";
                }
                knobs.push_back({{"name", slot}, {"default", def}, {"pot", line->at("pot")}});
                ui.push_back({{"param", slot}, {"knob", slot}, {"label", label}, {"group", group}});
                params[slot] = def * 10.0;
            }
        }

    ojson probes = ojson::array();
    std::size_t g = 0;
    for (const auto& b : pre)
        if (b.def->kind == "gain") {
            const std::string plate = plateNode(b);
            ++g;
            if (!plate.empty()) probes.push_back({{"label", "V" + std::to_string(g)}, {"node", plate}, {"full_scale", 100}});
        }
    probes.push_back({{"label", "OUT"}, {"node", "y"}, {"full_scale", 10}});

    ojson preamp;
    preamp["netlist"] = "preamp.net";
    if (stages.size() > 1) {
        ojson st = ojson::array();
        for (std::size_t s = 1; s < stages.size(); ++s) {
            const std::string n = std::to_string(s + 1);
            st.push_back({{"netlist", "stage" + n + ".net"},
                          {"links", ojson::array({{{"stage", s - 1}, {"from", pre[stages[s].front()].inNode}, {"source", "VL" + n}}})}});
        }
        preamp["stages"] = st;
    }
    preamp["tolerance"] = 2e-6;
    preamp["rail_source"] = "VRAIL";
    preamp["input_source"] = "VIN";
    preamp["output_node"] = "y";
    preamp["pot_min_ohms"] = 100;
    preamp["jack_label"] = "INPUT JACK";
    preamp["knobs"] = knobs;
    preamp["source_ohms"] = {{"resistors", {"RSRC"}}, {"default", 7000}, {"min", 10}};
    preamp["jacks"] = ojson::array({{{"name", "input"}, {"label", "Input"}, {"drive", "VIN"}, {"resistors", ojson::object()}}});

    ojson pw;
    pw["netlist"] = "poweramp.net";
    pw["tolerance"] = 1e-4;
    pw["input_source"] = "VAUDIO";
    pw["rail_node"] = "x";
    for (const auto& b : power)
        for (const auto& p : b.power)
            for (const auto& [key, value] : p.items()) pw[key] = value;
    pw["netlist"] = "poweramp.net";
    pw["input_source"] = "VAUDIO";
    pw["output_node"] = power.back().outNode;
    for (const char* key : {"ht_source", "ht_node", "load_resistor"})
        if (!pw.contains(key)) throw BuildError("block " + power.back().name + ": the power amp needs '" + key + "' (a *@power line)");
    if (!presence.is_null()) pw["presence"] = presence;
    if (!pw.contains("supply"))
        pw["supply"] = {{"mains_hz", 50}, {"vac_peak", 538}, {"rect_source_ohms", 42}, {"ht_dc_source", 490}, {"rect_drop", 1.4},
                        {"reservoir_farads", 100e-6}, {"tie_ohms", 1.0}, {"settle_seconds", 0.15}};

    ojson j;
    j["id"] = recipe.id;
    j["name"] = recipe.name;
    j["category"] = "other";
    j["ui"] = ui;
    if (isColour(recipe.colour)) j["theme"] = {{"accent", recipe.colour}};
    j["presets"] = ojson::array({{{"name", "Default"}, {"params", params}}});
    j["probes"] = probes;
    j["preamp"] = preamp;
    j["power"] = pw;
    j["lite"] = liteDefaults();
    return j.dump(1);
}

std::string oneLine(std::string s) {
    for (char& c : s)
        if (c == '\r' || c == '\n') c = ' ';
    return s;
}

AmpBuildResult build(const AmpRecipe& recipe, const BlockCatalogue& catalogue, bool monolithic) {
    // The blocks, checked: known variants, unique instance ids, the preamp first and the power section (an optional pi, then the power block) last.
    std::vector<Block> pre, power;
    std::set<std::string> ids;
    for (const auto& inst : recipe.blocks) {
        const std::string what = inst.kind + "/" + inst.variant + " version " + std::to_string(inst.version);
        if (inst.instance.empty()) throw BuildError("block " + what + " has no instance id");
        for (char c : inst.instance)
            if (!std::isalnum(static_cast<unsigned char>(c))) throw BuildError("instance id '" + inst.instance + "' must be letters and digits");
        if (!ids.insert(inst.instance).second) throw BuildError("instance id '" + inst.instance + "' is used twice");
        Block b;
        b.inst = &inst;
        b.def = catalogue.find(inst.kind, inst.variant, inst.version);
        if (!b.def) throw BuildError("block " + inst.instance + ": the catalogue has no " + what);
        b.name = inst.instance + " (" + inst.kind + "/" + inst.variant + " v" + std::to_string(b.def->version) + ")";
        if (isPreampKind(inst.kind)) {
            if (!power.empty()) throw BuildError("block " + b.name + " comes after the power section");
            pre.push_back(std::move(b));
        } else if (isPowerKind(inst.kind)) {
            if (!power.empty() && power.back().def->kind == "power") throw BuildError("block " + b.name + " comes after the power block");
            if (inst.kind == "pi" && !power.empty()) throw BuildError("block " + b.name + ": the amp already has a phase inverter");
            power.push_back(std::move(b));
        } else {
            throw BuildError("block " + b.name + ": unknown kind '" + inst.kind + "'");
        }
    }
    if (pre.empty()) throw BuildError("the amp has no preamp blocks");
    if (power.empty() || power.back().def->kind != "power") throw BuildError("the amp has no power block");

    joinBlocks(pre, power);
    const auto stages = groupStages(pre, monolithic);

    AmpBuildResult r;
    double totalMa = 0.0;
    for (const auto& b : pre) totalMa += b.def->supplyMilliamps;
    std::vector<std::string> all;
    const std::string title = "* " + oneLine(recipe.name) + ": built by the amp builder";
    for (std::size_t s = 0; s < stages.size(); ++s) {
        const std::string n = std::to_string(s + 1);
        double stageMa = 0.0;
        for (std::size_t i : stages[s]) stageMa += pre[i].def->supplyMilliamps;
        std::string text = title + ", preamp stage " + n + " of " + std::to_string(stages.size()) + ".\n\n" + writeSupply(stageMa, totalMa);
        if (s == 0) text += kInputSection;
        else text += "S VL" + n + " " + pre[stages[s].front()].inNode + " 1 0\n";
        for (std::size_t i : stages[s]) {
            text += "\n* " + pre[i].name + "\n" + pre[i].body;
            elementNames(pre[i].body, all, &r.partNames);
        }
        // What hangs on the output in the next netlist, repeated as its linear load.
        const Block& next = s + 1 < stages.size() ? pre[stages[s + 1].front()] : power.front();
        const std::string load = inputLoadAt(next, pre[stages[s].back()].outNode);
        if (!load.empty()) text += "\n* the input load of " + next.name + "\n" + load;
        r.files[s == 0 ? "preamp.net" : "stage" + n + ".net"] = text;
    }
    std::string pw = title + ", power amp.\n\nS VAUDIO pin 50k 0\n";
    for (const auto& b : power) {
        pw += "\n* " + b.name + "\n" + b.body;
        elementNames(b.body, all, &r.partNames);
    }
    r.files["poweramp.net"] = pw;

    // A fragment name without its `$` would clash when a variant is used twice.
    std::set<std::string> seen{"VIN", "RSRC", "RPU1", "RPU2", "LPU1", "LPU2", "CPU", "RPL", "SWK1", "SWK2", "SWK4", "CCAB1", "CCAB2", "CCAB4", "VAUDIO", "VRAIL"};
    for (const auto& name : all)
        if (!seen.insert(name).second) throw BuildError("two parts are named '" + name + "' (a fragment name without its $ placeholder?)");
    for (const char* fixed : {"RSRC", "RPU1", "RPU2", "CPU", "RPL", "SWK1", "CCAB1", "SWK2", "CCAB2", "SWK4", "CCAB4"}) r.partNames.push_back(fixed);

    r.ampJson = writeAmpJson(recipe, pre, power, stages);

    // Everything must parse and load as written: a build that says ok always plays.
    for (const auto& [file, text] : r.files) {
        try {
            parseNetlist(text, file);
        } catch (const std::exception& e) {
            throw BuildError(e.what());
        }
    }
    r.ok = true;
    try {
        loadBuiltAmp(r);
    } catch (const std::exception& e) {
        throw BuildError(std::string("amp.json: ") + e.what());
    }
    return r;
}

}  // namespace

AmpBuildResult buildAmp(const AmpRecipe& recipe, const BlockCatalogue& catalogue, bool monolithic) {
    try {
        return build(recipe, catalogue, monolithic);
    } catch (const std::exception& e) {
        AmpBuildResult r;
        r.error = e.what();
        return r;
    }
}

AmpDef loadBuiltAmp(const AmpBuildResult& result) {
    if (!result.ok) throw std::runtime_error("the amp was not built: " + result.error);
    return loadAmpDef(result.ampJson, [&](const std::string& file) {
        const auto it = result.files.find(file);
        if (it == result.files.end()) throw std::runtime_error("the built amp has no file '" + file + "'");
        return it->second;
    });
}

}  // namespace sas
