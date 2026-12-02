#include "sas/amp_builder.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include <nlohmann/json.hpp>

#include "sas/netlist.h"
#include "sas/preamp.h"

namespace sas {

using ojson = nlohmann::ordered_json;

namespace {

struct BuildError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

}  // namespace

const std::vector<std::string>& builtGainSlots() {
    static const std::vector<std::string> slots{"volume", "volume2", "clean_gain", "gain4", "gain5"};
    return slots;
}

bool removeBlock(AmpRecipe& recipe, const std::string& instance) {
    const auto it = std::find_if(recipe.blocks.begin(), recipe.blocks.end(), [&](const BlockInstance& b) { return b.instance == instance; });
    if (instance.empty() || it == recipe.blocks.end()) return false;
    recipe.blocks.erase(it);
    const std::string part = instance + "_", tube = "T:" + instance + "_";
    for (auto e = recipe.partFactors.begin(); e != recipe.partFactors.end();) {
        if (e->first.rfind(part, 0) == 0 || e->first.rfind(tube, 0) == 0) e = recipe.partFactors.erase(e);
        else ++e;
    }
    return true;
}

namespace {

// The second word of every element line of a built amp's netlists: its parts and tubes ("R G1_RK ..." -> G1_RK, "T G1_V ..." -> G1_V).
std::set<std::string> elementsOf(const AmpBuildResult& built) {
    std::set<std::string> names;
    for (const auto& [file, text] : built.files) {
        std::istringstream is(text);
        for (std::string line; std::getline(is, line);) {
            std::istringstream ls(line);
            std::string first, second;
            if (!(ls >> first >> second) || first[0] == '*' || first[0] == '.') continue;
            names.insert(second);
        }
    }
    return names;
}

}  // namespace

void dropVanishedEdits(AmpRecipe& recipe, const std::string& instance, const AmpBuildResult& built) {
    if (instance.empty()) return;
    const auto names = elementsOf(built);
    const std::string part = instance + "_", tube = "T:" + instance + "_";
    for (auto e = recipe.partFactors.begin(); e != recipe.partFactors.end();) {
        const std::string& key = e->first;
        const bool own = key.rfind(part, 0) == 0 || key.rfind(tube, 0) == 0;
        if (own && names.count(key.rfind("T:", 0) == 0 ? key.substr(2) : key) == 0) e = recipe.partFactors.erase(e);
        else ++e;
    }
}

namespace {

// A knob of a block that the built amp has: every one but the gain pot of a fixed stage.
bool hasKnob(const BlockInstance* inst, const BlockKnobDef& k) { return !(k.role == "gain" && inst->fixedGain); }

// The plugin slot of every knob of every block (by block, then by role), in signal order: the preamp blocks, then the power section. A gain
// pot takes the next of builtGainSlots() (a fixed stage has none), any other knob its role. writeAmpJson and buildDrawings both take the
// slots from here, so the drawing's pots name the knobs amp.json gives. `List` holds anything with `inst` and `def`. Throws BuildError for
// too many gain pots, or more gain stages than there are slots (fixed ones too: the five-stage limit is the amp's, not its knobs').
template <class List>
std::map<const BlockInstance*, std::map<std::string, std::string>> knobSlots(const List& pre, const List& power) {
    const auto& gainSlots = builtGainSlots();
    std::size_t gains = 0, stages = 0;
    for (const auto* list : {&pre, &power})
        for (const auto& b : *list) {
            stages += b.def->kind == "gain";
            for (const auto& k : b.def->knobs) gains += k.role == "gain" && hasKnob(b.inst, k);
        }
    if (gains > gainSlots.size())
        throw BuildError("the amp has " + std::to_string(gains) +
                         " gain pots: at most five (they play on the volume, volume2, clean_gain, gain4 and gain5 knobs)");
    if (stages > gainSlots.size())
        throw BuildError("the amp has " + std::to_string(stages) + " gain stages: at most five");
    std::map<const BlockInstance*, std::map<std::string, std::string>> slots;
    std::size_t gain = 0;
    for (const auto* list : {&pre, &power})
        for (const auto& b : *list)
            for (const auto& k : b.def->knobs)
                if (hasKnob(b.inst, k)) slots[b.inst][k.role] = k.role == "gain" ? gainSlots[gain++] : k.role;
    return slots;
}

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

constexpr double kPotMinOhms = 100.0;  // amp.json preamp.pot_min_ohms of a built amp (writeAmpJson)

// The *@knob payload of a fragment line, or null when the line is not one.
ojson knobLine(const std::string& line) {
    const auto start = line.find_first_not_of(" \t");
    if (start == std::string::npos || line.compare(start, 7, "*@knob ") != 0) return nullptr;
    const ojson j = ojson::parse(line.substr(start + 7), nullptr, false);
    return j.is_object() ? j : ojson(nullptr);
}

// The gain pot of a fixed stage as two resistors: the pot's sections at its default position, valued as Preamp::potValues values them
// (potTaper, the built amp's pot_min_ohms), written with six significant digits ("774.573k").
struct FixedPot {
    std::string top, bottom;  // the pot's section names in the fragment ("$VRT", "$VRB")
    std::string topValue, bottomValue;
};

std::string ohmsText(double ohms) {
    if (ohms >= 1e6) return num(ohms / 1e6) + "M";
    if (ohms >= 1e3) return num(ohms / 1e3) + "k";
    return num(ohms);
}

FixedPot fixedGainPot(const BlockVariantDef& def, const std::string& what) {
    for (const auto& line : lines(def.fragment)) {
        const ojson k = knobLine(line);
        if (k.is_null() || k.value("role", "") != "gain") continue;
        const ojson pot = k.value("pot", ojson());
        if (!pot.is_object() || pot.value("type", "") != "wiper" || !pot.contains("top") || !pot.contains("bottom") || !pot.contains("total") ||
            !pot.at("total").is_number())
            throw BuildError("block " + what + ": its gain pot is not a wiper pot with a top, a bottom and a total, so the stage cannot be fixed");
        static const std::map<std::string, Taper> tapers{{"linear", Taper::Linear}, {"log", Taper::Log}, {"log10", Taper::Log10},
                                                          {"log30", Taper::Log30}, {"revlog", Taper::RevLog}};
        const auto taper = tapers.find(pot.value("taper", ""));
        if (taper == tapers.end()) throw BuildError("block " + what + ": its gain pot has no taper the engine knows, so the stage cannot be fixed");
        const double total = pot.at("total").get<double>(), f = std::clamp(potTaper(taper->second, k.value("default", 0.5)), 0.0, 1.0);
        return {pot.at("top").get<std::string>(), pot.at("bottom").get<std::string>(), ohmsText(std::max(total * (1.0 - f), kPotMinOhms)),
                ohmsText(std::max(total * f, kPotMinOhms))};
    }
    throw BuildError("block " + what + " has no gain pot, so it cannot be fixed");
}

// The fragment of a fixed stage: the gain *@knob line left out, the pot's two sections replaced by the resistors $RFT and $RFB (same nodes).
std::string fixedFragment(const BlockVariantDef& def, const std::string& what) {
    const FixedPot p = fixedGainPot(def, what);
    std::string out;
    int replaced = 0;
    for (auto line : lines(def.fragment)) {
        const ojson k = knobLine(line);
        if (!k.is_null() && k.value("role", "") == "gain") continue;
        if (!isComment(line)) {
            const auto t = tokens(line);
            if (t.size() >= 4 && t[0] == "R" && (t[1] == p.top || t[1] == p.bottom)) {
                const bool top = t[1] == p.top;
                line = std::string("R ") + (top ? "$RFT " : "$RFB ") + t[2] + " " + t[3] + " " + (top ? p.topValue : p.bottomValue);
                ++replaced;
            }
        }
        out += line + "\n";
    }
    if (replaced != 2) throw BuildError("block " + what + ": the gain pot's sections " + p.top + " and " + p.bottom + " are not two resistor lines of its fragment");
    return out;
}

// One block of the recipe as it goes into a netlist.
struct Block {
    const BlockInstance* inst = nullptr;
    const BlockVariantDef* def = nullptr;
    std::string name;           // "G2 (gain/normal v1)", for errors
    std::string inNode, outNode;  // the nodes its ports are joined at
    std::string fragment;       // the variant's fragment, or a fixed stage's (fixedFragment)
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
            checkNames(b.fragment, b, "fragment");
            checkNames(b.def->inputLoad, b, "input load");
            const std::map<std::string, std::string> ports{{b.def->in, b.inNode}, {b.def->out, b.outNode}};
            b.body = renamePorts(prefixFragment(b.fragment, b.inst->instance + "_"), ports, &b);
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
    const auto slots = knobSlots(pre, power);
    std::size_t gains = 0;
    for (const auto* list : {&pre, &power})
        for (const auto& b : *list)
            for (const auto& k : b.def->knobs) gains += k.role == "gain" && hasKnob(b.inst, k);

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
                if (!hasKnob(b.inst, kd)) continue;  // a fixed stage's gain pot: two resistors in its fragment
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
                const std::string slot = slots.at(b.inst).at(role);
                std::string label, group;
                if (role == "gain") {
                    ++gain;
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
        if (inst.fixedGain && inst.kind != "gain") throw BuildError("block " + b.name + ": only a gain stage can have a fixed gain");
        b.fragment = inst.fixedGain ? fixedFragment(*b.def, b.name) : b.def->fragment;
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

// ---- the drawings -----------------------------------------------------------------------------------------------------------------------
//
// A tile (blocks/<kind>/<id>/tile.svg, tools/gen_block_tiles.py) is 360 high, its signal wire enters at (0, 250) and leaves at (width, 250).
// Its placeholders become, per block:
//   pot_$<role> (dial_, ptr_, lbl_)  the knob's slot: pot_volume, pot_volume2, pot_clean_gain, pot_gain4, pot_gain5 for the gain pots in
//                                     order (builtGainSlots), pot_<role> else
//   glow_$STAGE                       glow_<stage>_<instance> (the page reads the stage before the first '_'); $STAGE_B: <stage>_B
//   $STAGE                            the stage: INPUT, V<n>, the gain stage before a follower / stack / master between gain stages, OUT
//                                     after the last gain stage; PHASE for the phase inverter, POWER for the power block
//   $KEY ($KEY_B)                     the tube: a gain stage's or follower's netlist name (G2_V, so the page can swap its model), PI for
//                                     the phase inverter, PA and PB for the two sides of the power block (as the factory drawings)
//   diode_$                           diode_<stage>_<instance>_ (the page lights a diode with its stage)
//   $NAME                             <instance>_NAME, as the builder renames the fragment's parts: value anchors bind to the netlist
//   a lone $                          <instance> (wire_static_$, rail_$, tap_db_$...)
// Then every coordinate is moved to the tile's place (no <g transform>: the page's SVG parser does not move user-space gradients with a
// group), and the wires of one stage are numbered (wire_V1, wire_V1-2, ...) so every id is unique.
namespace {

constexpr double kTileHeight = 360.0, kTileSignal = 250.0, kRowPitch = 420.0, kTop = 20.0, kMaxWidth = 1320.0;
constexpr double kRailY = 20.0;  // the preamp's rail along each row, in tile coordinates (above every part of a tile)
const char* const kWireColour = "#6b5c44";

std::string fmt(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
}

// The absolute coordinates of a path moved by (dx, dy); relative commands are left as they are.
std::string shiftPath(const std::string& d, double dx, double dy) {
    std::string out;
    char cmd = 0;
    int index = 0;
    for (std::size_t i = 0; i < d.size();) {
        const char c = d[i];
        if (std::isalpha(static_cast<unsigned char>(c)) && c != 'e' && c != 'E') {
            cmd = c;
            index = 0;
            out += c;
            ++i;
            continue;
        }
        char* end = nullptr;
        const double v = std::strtod(d.c_str() + i, &end);
        const std::size_t len = std::size_t(end - (d.c_str() + i));
        if (len == 0) {
            out += c;
            ++i;
            continue;
        }
        double shift = 0.0;
        switch (cmd) {
            case 'M': case 'L': case 'T': case 'C': case 'S': case 'Q': shift = index % 2 == 0 ? dx : dy; break;
            case 'H': shift = dx; break;
            case 'V': shift = dy; break;
            case 'A': shift = index % 7 == 5 ? dx : index % 7 == 6 ? dy : 0.0; break;
            default: break;
        }
        out += shift == 0.0 ? d.substr(i, len) : fmt(v + shift);
        ++index;
        i += len;
    }
    return out;
}

// One attribute's number moved by `delta` (nothing if the tag has no such attribute).
void shiftAttr(std::string& tag, const std::string& name, double delta) {
    const std::string key = " " + name + "=\"";
    const std::size_t at = tag.find(key);
    if (at == std::string::npos) return;
    const std::size_t from = at + key.size(), to = tag.find('"', from);
    tag.replace(from, to - from, fmt(std::strtod(tag.c_str() + from, nullptr) + delta));
}

// Every tag of `text` moved by (dx, dy): paths, rects, ellipses and user-space gradients (the tiles' other gradients span their part's box).
std::string shiftTags(const std::string& text, double dx, double dy) {
    std::string out;
    std::size_t done = 0;
    for (std::size_t at = text.find('<'); at != std::string::npos; at = text.find('<', at + 1)) {
        const std::size_t end = text.find('>', at);
        if (end == std::string::npos) break;
        std::string tag = text.substr(at, end - at);
        const std::string name = tag.substr(1, tag.find_first_of(" />\t\n", 1) - 1);
        if (name == "path") {
            const std::size_t d = tag.find(" d=\"");
            if (d != std::string::npos) {
                const std::size_t to = tag.find('"', d + 4);
                tag.replace(d + 4, to - d - 4, shiftPath(tag.substr(d + 4, to - d - 4), dx, dy));
            }
        } else if (name == "rect") {
            shiftAttr(tag, "x", dx);
            shiftAttr(tag, "y", dy);
        } else if (name == "ellipse" || name == "circle") {
            shiftAttr(tag, "cx", dx);
            shiftAttr(tag, "cy", dy);
        } else if ((name == "radialGradient" || name == "linearGradient") && tag.find("userSpaceOnUse") != std::string::npos) {
            for (const char* a : {"cx", "fx", "x1", "x2"}) shiftAttr(tag, a, dx);
            for (const char* a : {"cy", "fy", "y1", "y2"}) shiftAttr(tag, a, dy);
        }
        out += text.substr(done, at - done) + tag;
        done = end;
    }
    return out + text.substr(done);
}

struct TileNames {
    std::string instance, stage, stageB, key, keyB;
    std::map<std::string, std::string> slots;  // knob role -> slot
};

std::string substitute(std::string t, const TileNames& n) {
    for (const auto& [role, slot] : n.slots)
        for (const char* what : {"pot_", "dial_", "ptr_", "lbl_"}) replaceAll(t, std::string(what) + "$" + role + "\"", what + slot + "\"");
    replaceAll(t, "glow_$STAGE_B\"", "glow_" + n.stageB + "\"");
    replaceAll(t, "glow_$STAGE\"", "glow_" + n.stage + "_" + n.instance + "\"");
    replaceAll(t, "$STAGE_B", n.stageB);
    replaceAll(t, "$STAGE", n.stage);
    replaceAll(t, "$KEY_B", n.keyB);
    replaceAll(t, "$KEY", n.key);
    replaceAll(t, "diode_$", "diode_" + n.stage + "_" + n.instance + "_");
    std::string out;
    out.reserve(t.size() + 256);
    for (std::size_t i = 0; i < t.size(); ++i) {
        if (t[i] != '$') {
            out += t[i];
            continue;
        }
        const bool named = i + 1 < t.size() && (std::isalnum(static_cast<unsigned char>(t[i + 1])) || t[i + 1] == '_');
        out += named ? n.instance + "_" : n.instance;
    }
    return out;
}

// The text between the tile's <defs> and </defs>, and between </defs> and </svg>.
void splitTile(const std::string& svg, const std::string& what, std::string& defs, std::string& body) {
    const std::size_t d0 = svg.find("<defs>"), d1 = svg.find("</defs>"), end = svg.rfind("</svg>");
    if (d0 == std::string::npos || d1 == std::string::npos || end == std::string::npos || d1 > end)
        throw std::runtime_error("the tile of " + what + " is not a tile.svg (no <defs> ... </defs> ... </svg>)");
    defs = svg.substr(d0 + 6, d1 - d0 - 6);
    body = svg.substr(d1 + 7, end - d1 - 7);
}

double tileWidth(const std::string& svg, const std::string& what) {
    const std::size_t at = svg.find(" width=\"");
    const double w = at == std::string::npos ? 0.0 : std::strtod(svg.c_str() + at + 8, nullptr);
    if (!(w > 0.0)) throw std::runtime_error("the tile of " + what + " has no width");
    return w;
}

// The start (x, y) of a tile's rail stub (`rail_$`, the dashed piece of the rail its decoupling hangs on), if it has one.
bool railStub(const std::string& svg, double& x, double& y) {
    const std::size_t at = svg.find("id=\"rail_$\"");
    if (at == std::string::npos) return false;
    const std::size_t m = svg.find(" d=\"M", at);
    if (m == std::string::npos) return false;
    char* end = nullptr;
    x = std::strtod(svg.c_str() + m + 5, &end);
    y = std::strtod(end + 1, nullptr);
    return true;
}

struct Tile {
    std::string defs, body;  // placeholders replaced, at the origin
    double width = 0.0;
    std::string stage;       // the stage of its wires (the return wire after it takes it too)
    bool rail = false;
    double railX = 0.0, railY = 0.0;
    bool db = false;           // the tap marker of the second phase (tap_db_$): the phase inverter's output, the power block's input
    double dbX = 0.0, dbY = 0.0;
};

// The centre of the tile's ellipse `id`, if it has one.
bool marker(const std::string& svg, const std::string& id, double& x, double& y) {
    const std::size_t at = svg.find("id=\"" + id + "\"");
    if (at == std::string::npos) return false;
    const std::size_t end = svg.find('>', at), cx = svg.find(" cx=\"", at), cy = svg.find(" cy=\"", at);
    if (cx > end || cy > end) return false;
    x = std::strtod(svg.c_str() + cx + 5, nullptr);
    y = std::strtod(svg.c_str() + cy + 5, nullptr);
    return true;
}

// Erases the tag whose id is `id` (with its line break), if the tile has it; returns where it was (npos if not).
std::size_t eraseTag(std::string& svg, const std::string& id) {
    const std::size_t at = svg.find("id=\"" + id + "\"");
    if (at == std::string::npos) return std::string::npos;
    const std::size_t from = svg.rfind('<', at);
    std::size_t to = svg.find('>', at) + 1;
    if (to < svg.size() && svg[to] == '\n') ++to;
    svg.erase(from, to - from);
    return from;
}

// The tile of a fixed gain stage: its gain knob (pot_$gain and its dial, pointer and label anchor) replaced by the two resistors of the
// divider, $RFT above the wiper and $RFB below it, in the knob's place (the gain tiles bring the signal down to the knob's top, take the
// output from its right and ground it below it), each with its value anchor (the netlist's value, so the page can edit it), in the look and
// gradient of the tile's own plate resistor (res_$RA).
std::string fixedTile(std::string svg, const FixedPot& pot, const std::string& what) {
    double cx = 0.0, cy = 0.0;
    if (!marker(svg, "pot_$gain", cx, cy)) throw std::runtime_error("the tile of " + what + " has no gain knob (pot_$gain) to replace");
    const std::size_t ra = svg.find("<rect id=\"res_$RA\""), fill = ra == std::string::npos ? ra : svg.find(" fill=\"", ra);
    if (fill == std::string::npos || fill > svg.find('>', ra)) throw std::runtime_error("the tile of " + what + " has no plate resistor (res_$RA) to draw the fixed gain with");
    const std::string paint = svg.substr(fill + 7, svg.find('"', fill + 7) - fill - 7);
    std::size_t at = eraseTag(svg, "pot_$gain");
    for (const char* id : {"dial_$gain", "ptr_$gain", "lbl_$gain"}) {
        const std::size_t gone = eraseTag(svg, id);
        if (gone != std::string::npos && gone < at) at = gone;
    }
    std::string parts = "<path id=\"wire_$STAGE\" d=\"M" + fmt(cx) + "," + fmt(cy - 18) + " V" + fmt(cy + 18) + " M" + fmt(cx) + "," + fmt(cy) + " H" +
                        fmt(cx + 18) + "\" fill=\"none\" stroke=\"" + kWireColour + "\" stroke-width=\"3.5\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n";
    int n = 90;
    for (const auto& [name, value, y0] : {std::tuple<const char*, std::string, double>{"RFT", pot.topValue, cy - 54}, {"RFB", pot.bottomValue, cy + 2}}) {
        parts += "<rect id=\"res_$" + std::string(name) + "\" x=\"" + fmt(cx - 7) + "\" y=\"" + fmt(y0) + "\" width=\"14\" height=\"36\" rx=\"3\" fill=\"" + paint +
                 "\" stroke=\"#5a4630\" stroke-width=\"1\"/>\n";
        parts += "<path id=\"res_$" + std::string(name) + "_bands\" d=\"M" + fmt(cx - 7) + "," + fmt(y0 + 8) + " H" + fmt(cx + 7) + " M" + fmt(cx - 7) + "," +
                 fmt(y0 + 14) + " H" + fmt(cx + 7) + " M" + fmt(cx - 7) + "," + fmt(y0 + 20) + " H" + fmt(cx + 7) +
                 "\" fill=\"none\" stroke=\"#7a3b1f\" stroke-width=\"3\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n";
        parts += "<ellipse id=\"valR_" + std::to_string(n++) + "_" + value + "@R:$" + name + "\" cx=\"" + fmt(cx - 12) + "\" cy=\"" + fmt(y0 + 20) +
                 "\" rx=\"1\" ry=\"1\" fill=\"none\" stroke=\"none\"/>\n";
    }
    svg.insert(at, parts);
    return svg;
}

class Sheet {
public:
    explicit Sheet(std::string gradientPrefix) : prefix(std::move(gradientPrefix)) {}
    std::vector<std::string> defs;
    std::string body;
    double width = 0.0, rows = 1.0;
    int nGrad = 0;
    std::vector<std::pair<double, int>> placed;  // where lay() put each tile: x, row

    static double top(int row) { return kTop + row * kRowPitch; }
    static double signal(int row) { return top(row) + kTileSignal; }

    void path(const std::string& id, const std::string& d, const std::string& stroke, double w, const std::string& fill = "none", const std::string& extra = "") {
        body += "<path" + (id.empty() ? std::string() : " id=\"" + id + "\"") + " d=\"" + d + "\" fill=\"" + fill + "\" stroke=\"" + stroke +
                "\" stroke-width=\"" + fmt(w) + "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"" + extra + "/>\n";
    }
    void wire(const std::string& stage, const std::string& d) { path("wire_" + stage, d, kWireColour, 3.5); }
    std::string gradient(const std::string& kind, const std::string& geometry, const std::vector<std::pair<std::string, std::string>>& stops) {
        const std::string id = prefix + std::to_string(++nGrad);
        std::string s = "<" + kind + " id=\"" + id + "\" " + geometry + ">";
        for (const auto& [o, c] : stops) s += "<stop offset=\"" + o + "\" stop-color=\"" + c + "\"/>";
        defs.push_back(s + "</" + kind + ">");
        return "url(#" + id + ")";
    }
    void resistorH(const std::string& name, double x0, double cy, const std::string& value) {
        const std::string f = gradient("linearGradient", "x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"", {{"0", "#e6c98c"}, {"1", "#a88a52"}});
        body += "<rect id=\"res_" + name + "\" x=\"" + fmt(x0) + "\" y=\"" + fmt(cy - 7) + "\" width=\"36\" height=\"14\" rx=\"3\" fill=\"" + f +
                "\" stroke=\"#5a4630\" stroke-width=\"1\"/>\n";
        path("res_" + name + "_bands", "M" + fmt(x0 + 8) + "," + fmt(cy - 7) + " V" + fmt(cy + 7) + " M" + fmt(x0 + 14) + "," + fmt(cy - 7) + " V" +
                                           fmt(cy + 7) + " M" + fmt(x0 + 20) + "," + fmt(cy - 7) + " V" + fmt(cy + 7), "#7a3b1f", 3);
        anchor('C', x0 + 18, cy - 16, value, "R:" + name);
    }
    void capacitor(const std::string& name, double cx, double cy, const std::string& value) {  // vertical plates, in a horizontal wire
        const std::string f = gradient("linearGradient", "x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\"", {{"0", "#f0d27a"}, {"1", "#a67c2e"}});
        for (const auto& [suffix, x] : {std::pair<const char*, double>{"a", cx - 6}, {"b", cx + 2}})
            body += "<rect id=\"cap_" + name + suffix + "\" x=\"" + fmt(x) + "\" y=\"" + fmt(cy - 18) + "\" width=\"4\" height=\"36\" rx=\"1\" fill=\"" + f +
                    "\" stroke=\"#5a4630\" stroke-width=\"0.8\"/>\n";
        anchor('C', cx, cy + 26, value, "C:" + name);
    }
    void anchor(char kind, double x, double y, const std::string& text, const std::string& comp) {
        body += "<ellipse id=\"val" + std::string(1, kind) + "_" + std::to_string(++nVal) + "_" + text + "@" + comp + "\" cx=\"" + fmt(x) + "\" cy=\"" +
                fmt(y) + "\" rx=\"1\" ry=\"1\" fill=\"none\" stroke=\"none\"/>\n";
    }

    // The tiles left to right from x0 on the first row, a new row (back to x = 60, the return wire coming down at x = 30) when the next
    // tile would pass `maxWidth`; `endRoom` is kept free after the last tile. Returns the right end of the last tile; `row` its row. With
    // `rails`, a dashed rail along the top of each row that has tiles with a rail stub, from the first stub to near the end of the last
    // such tile, each stub joined to it.
    double lay(const std::vector<Tile>& tiles, double x0, double endRoom, double maxWidth, int& row, bool rails) {
        double x = x0;
        row = 0;
        struct Stub {
            double x, y, tileEnd;
        };
        std::vector<Stub> stubs;  // of the current row
        auto drawRail = [&] {
            if (stubs.empty()) return;
            double lo = stubs.front().x, hi = lo;
            std::string d;
            for (const auto& st : stubs) {
                lo = std::min(lo, st.x);
                hi = std::max(hi, st.tileEnd - 30.0);
                d += " M" + fmt(st.x) + "," + fmt(top(row) + kRailY) + " V" + fmt(st.y);
            }
            path("rail" + std::to_string(row), "M" + fmt(lo - 20) + "," + fmt(top(row) + kRailY) + " H" + fmt(hi + 20) + d, "#7a6a4c", 2, "none",
                 " stroke-dasharray=\"6 5\"");
            stubs.clear();
        };
        for (std::size_t i = 0; i < tiles.size(); ++i) {
            const Tile& t = tiles[i];
            const double room = i + 1 == tiles.size() ? endRoom : 30.0;
            if (x + t.width + room > maxWidth && x > 60.0 && i > 0) {
                // The return wire: on to the right, down between the rows, back to the left, down to the next row's signal.
                const double right = x + 20.0, back = top(row + 1) - 22.0;
                wire(tiles[i - 1].stage, "M" + fmt(x) + "," + fmt(signal(row)) + " H" + fmt(right) + " V" + fmt(back) + " H30 V" + fmt(signal(row + 1)) + " H60");
                width = std::max(width, right + 10.0);
                if (rails) drawRail();
                ++row;
                x = 60.0;
            }
            placed.push_back({x, row});
            defs.push_back(shiftTags(t.defs, x, top(row)));
            body += shiftTags(t.body, x, top(row));
            if (t.rail) stubs.push_back({x + t.railX, top(row) + t.railY, x + t.width});
            x += t.width;
            width = std::max(width, x);
        }
        if (rails) drawRail();
        rows = row + 1;
        return x;
    }

    // The SVG text, the wires of one stage numbered so that every id is unique.
    std::string text() {
        std::map<std::string, int> seen;
        std::string out;
        std::size_t done = 0;
        for (std::size_t at = body.find("id=\"wire_"); at != std::string::npos; at = body.find("id=\"wire_", at + 1)) {
            const std::size_t from = at + 9, to = body.find('"', from);
            const std::string key = body.substr(from, to - from);
            if (key.rfind("static", 0) == 0 || key.find('-') != std::string::npos) continue;  // "wire_POWER-ot": already a piece of its own
            const int n = ++seen[key];
            out += body.substr(done, from - done) + (n == 1 ? key : key + "-" + std::to_string(n));
            done = to;
        }
        out += body.substr(done);
        const int w = int(std::ceil(width + 20.0)), h = int(std::ceil(top(int(rows) - 1) + kTileHeight + 10.0));
        std::string d;
        for (const auto& g : defs)
            if (!g.empty()) d += g + (g.back() == '\n' ? "" : "\n");
        return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + std::to_string(w) + "\" height=\"" +
               std::to_string(h) + "\" viewBox=\"0 0 " + std::to_string(w) + " " + std::to_string(h) + "\">\n<defs>\n" + d + "</defs>\n" + out + "</svg>\n";
    }

private:
    std::string prefix;
    int nVal = 0;
};

// The name of a fragment's first tube (`T $V ...` -> "V").
std::string firstTube(const std::string& fragment) {
    for (const auto& line : lines(fragment)) {
        const auto t = tokens(line);
        if (t.size() >= 2 && (t[0] == "T" || t[0] == "P") && t[1].size() > 1 && t[1][0] == '$') return t[1].substr(1);
    }
    return {};
}

}  // namespace

AmpDrawings buildDrawings(const AmpRecipe& recipe, const BlockCatalogue& catalogue) {
    struct Item {
        const BlockInstance* inst;
        const BlockVariantDef* def;
    };
    std::vector<Item> pre, power;
    for (const auto& inst : recipe.blocks) {
        const BlockVariantDef* def = catalogue.find(inst.kind, inst.variant, inst.version);
        if (!def) throw std::runtime_error("block " + inst.instance + ": the catalogue has no " + inst.kind + "/" + inst.variant);
        (isPowerKind(inst.kind) ? power : pre).push_back({&inst, def});
    }

    // The knob slots, as writeAmpJson gives them.
    auto slots = knobSlots(pre, power);

    // The stages: the probe labels of the built amp.
    std::size_t gains = 0, lastGain = 0;
    for (std::size_t i = 0; i < pre.size(); ++i)
        if (pre[i].def->kind == "gain") {
            ++gains;
            lastGain = i;
        }
    std::vector<Tile> preTiles, powerTiles;
    std::string stage = "INPUT";
    std::size_t g = 0;
    for (std::size_t i = 0; i < pre.size(); ++i) {
        const auto& [inst, def] = pre[i];
        const std::string what = inst->instance + " (" + def->kind + "/" + def->id + ")";
        TileNames n;
        n.instance = inst->instance;
        if (def->kind == "gain") stage = "V" + std::to_string(++g);
        else if (def->kind != "input" && (gains == 0 || i > lastGain)) stage = "OUT";
        n.stage = n.stageB = stage;
        n.key = n.keyB = inst->instance + "_" + firstTube(def->fragment);
        n.slots = slots[inst];
        Tile t;
        splitTile(substitute(inst->fixedGain ? fixedTile(def->tileSvg, fixedGainPot(*def, what), what) : def->tileSvg, n), what, t.defs, t.body);
        t.width = tileWidth(def->tileSvg, what);
        t.stage = stage;
        t.rail = railStub(def->tileSvg, t.railX, t.railY);
        preTiles.push_back(std::move(t));
    }
    for (const auto& [inst, def] : power) {
        const std::string what = inst->instance + " (" + def->kind + "/" + def->id + ")";
        TileNames n;
        n.instance = inst->instance;
        n.stage = def->kind == "pi" ? "PHASE" : "POWER";
        n.stageB = n.stage + "_B";
        n.key = def->kind == "pi" ? "PI" : "PA";
        n.keyB = "PB";
        n.slots = slots[inst];
        Tile t;
        splitTile(substitute(def->tileSvg, n), what, t.defs, t.body);
        t.width = tileWidth(def->tileSvg, what);
        t.stage = n.stage;
        t.db = marker(def->tileSvg, "tap_db_$", t.dbX, t.dbY);
        powerTiles.push_back(std::move(t));
    }

    AmpDrawings out;
    {
        // The input jack and the guitar's source resistance with the pickup's capacitance across it, then the tiles, then the arrow.
        Sheet s("preamp_g");
        const double y = Sheet::signal(0);
        const std::string jack = s.gradient("radialGradient", "cx=\"30\" cy=\"" + fmt(y) + "\" r=\"13\" gradientUnits=\"userSpaceOnUse\"", {{"0", "#d9d0b8"}, {"1", "#5f5846"}});
        s.wire("INPUT", "M43," + fmt(y) + " H60 M96," + fmt(y) + " H130 M50," + fmt(y) + " V" + fmt(y + 40) + " H72 M84," + fmt(y + 40) + " H106 V" + fmt(y));
        s.body += "<ellipse id=\"jack_in\" cx=\"30\" cy=\"" + fmt(y) + "\" rx=\"13\" ry=\"13\" fill=\"" + jack + "\" stroke=\"#9a8760\" stroke-width=\"1.5\"/>\n";
        s.body += "<ellipse id=\"jack_hole\" cx=\"30\" cy=\"" + fmt(y) + "\" rx=\"5\" ry=\"5\" fill=\"#14110d\" stroke=\"#3b3329\" stroke-width=\"1\"/>\n";
        s.resistorH("RSRC", 60, y, "7k");
        s.capacitor("CPU", 78, y + 40, "110p");
        int row = 0;
        const double end = s.lay(preTiles, 130.0, 40.0, kMaxWidth, row, true);
        const double ay = Sheet::signal(row);
        const std::string f = s.gradient("linearGradient", "x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"", {{"0", "#d9b866"}, {"1", "#8a6d2c"}});
        s.path("next_power", "M" + fmt(end + 4) + "," + fmt(ay - 8) + " V" + fmt(ay + 8) + " L" + fmt(end + 26) + "," + fmt(ay) + " Z", "#8c7a55", 1.5, f);
        s.width = std::max(s.width, end + 26);
        out.preampSvg = s.text();
    }
    {
        // From the preamp (an arrow in), the phase inverter and the power block, the output transformer's secondary to the speaker.
        Sheet s("power_g");
        const double y = Sheet::signal(0);
        const std::string f = s.gradient("linearGradient", "x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"", {{"0", "#d9b866"}, {"1", "#8a6d2c"}});
        s.path("", "M8," + fmt(y - 8) + " V" + fmt(y + 8) + " L30," + fmt(y) + " Z", "#8c7a55", 1.5, f);
        s.wire("OUT-in", "M30," + fmt(y) + " H40");
        int row = 0;
        const double end = s.lay(powerTiles, 40.0, 90.0, 1e9, row, false);  // one row: a phase inverter and a power block are about 1400 wide
        // The second phase: from the phase inverter's db marker down under both tiles and up to the power block's.
        if (powerTiles.size() == 2 && powerTiles[0].db && powerTiles[1].db) {
            const double top = Sheet::top(0), x0 = s.placed[0].first + powerTiles[0].dbX, x1 = s.placed[1].first + powerTiles[1].dbX;
            s.wire("PHASE", "M" + fmt(x0) + "," + fmt(top + powerTiles[0].dbY) + " V" + fmt(top + 356) + " H" + fmt(x1) + " V" + fmt(top + powerTiles[1].dbY));
        }
        const double sy = Sheet::signal(row), cx = end + 44, top = sy + 14;
        s.wire("SPEAKER", "M" + fmt(end) + "," + fmt(sy) + " H" + fmt(cx) + " V" + fmt(top));
        const std::string mf = s.gradient("linearGradient", "x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"", {{"0", "#6b6350"}, {"1", "#2a251d"}});
        const std::string cf = s.gradient("linearGradient", "x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\"", {{"0", "#4a4338"}, {"1", "#16130f"}});
        s.body += "<rect id=\"spk_magnet_p\" x=\"" + fmt(cx - 10) + "\" y=\"" + fmt(top) + "\" width=\"20\" height=\"10\" rx=\"2\" fill=\"" + mf +
                  "\" stroke=\"#9a8760\" stroke-width=\"1.5\"/>\n";
        s.path("spk_cone_p", "M" + fmt(cx - 10) + "," + fmt(top + 10) + " H" + fmt(cx + 10) + " L" + fmt(cx + 24) + "," + fmt(top + 52) + " H" + fmt(cx - 24) + " Z",
               "#9a8760", 1.5, cf);
        s.body += "<ellipse id=\"spk_dust_p\" cx=\"" + fmt(cx) + "\" cy=\"" + fmt(top + 45) + "\" rx=\"10\" ry=\"3\" fill=\"#0d0c0a\" stroke=\"none\" stroke-width=\"1\"/>\n";
        s.width = std::max(s.width, cx + 24);
        out.powerSvg = s.text();
    }
    return out;
}

}  // namespace sas
