#include "sas/amp_library.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
#endif

namespace sas {

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;

namespace {

constexpr int kFormat = 1;

fs::path pathFromUtf8(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string utf8Of(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string envVar(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t n = 0;
    std::string out;
    if (_dupenv_s(&value, &n, name) == 0 && value) out = value;
    std::free(value);
    return out;
#else
    const char* v = std::getenv(name);
    return v ? v : "";
#endif
}

struct ParseError {
    std::string message;
};

[[noreturn]] void fail(const std::string& message) { throw ParseError{message}; }

const ojson& field(const ojson& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end()) fail(std::string("the key \"") + key + "\" is missing");
    return *it;
}

std::string stringField(const ojson& obj, const char* key) {
    const ojson& v = field(obj, key);
    if (!v.is_string()) fail(std::string("the key \"") + key + "\" must be text");
    return v.get<std::string>();
}

int intField(const ojson& obj, const char* key) {
    const ojson& v = field(obj, key);
    if (!v.is_number_integer()) fail(std::string("the key \"") + key + "\" must be a whole number");
    const long long n = v.get<long long>();
    if (n < -2147483647LL || n > 2147483647LL) fail(std::string("the key \"") + key + "\" is out of range");
    return static_cast<int>(n);
}

// Windows file names: no <>:"/\|?*, no control characters, no trailing dots or spaces, no reserved device names.
std::string sanitiseFileName(const std::string& name) {
    std::string s;
    for (unsigned char c : name) s += (c < 32 || std::string("<>:\"/\\|?*").find(static_cast<char>(c)) != std::string::npos) ? '_' : static_cast<char>(c);
    if (s.size() > 100) {
        s.resize(100);
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();  // do not cut a UTF-8 sequence
        if (!s.empty() && (static_cast<unsigned char>(s.back()) & 0x80)) s.pop_back();            // drop the lead byte of a cut one
    }
    const auto notTrim = [](char c) { return c != ' ' && c != '.'; };
    const auto first = std::find_if(s.begin(), s.end(), notTrim);
    const auto last = std::find_if(s.rbegin(), s.rend(), notTrim).base();
    s = first < last ? std::string(first, last) : std::string();
    if (s.empty()) s = "Amp";
    std::string upper = s.substr(0, s.find('.'));
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    static const char* const reserved[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                           "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    for (const char* r : reserved)
        if (upper == r) return "_" + s;
    return s;
}

std::optional<std::string> readText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct Found {
    LibraryEntry entry;
    AmpRecipe recipe;
};

}  // namespace

std::string recipeToJson(const AmpRecipe& recipe) {
    ojson j = ojson::object();
    j["format"] = kFormat;
    j["id"] = recipe.id;
    j["name"] = recipe.name;
    j["colour"] = recipe.colour;
    ojson blocks = ojson::array();
    for (const auto& b : recipe.blocks) {
        ojson o = ojson::object();
        o["instance"] = b.instance;
        o["kind"] = b.kind;
        o["variant"] = b.variant;
        o["version"] = b.version;
        if (b.fixedGain) o["fixedGain"] = true;  // only for a fixed stage: a recipe without fixed stages is written as before
        blocks.push_back(std::move(o));
    }
    j["blocks"] = std::move(blocks);
    ojson factors = ojson::object();
    for (const auto& [name, f] : recipe.partFactors) factors[name] = f;  // std::map: sorted by name
    j["partFactors"] = std::move(factors);
    j["nextInstance"] = recipe.nextInstance;
    return j.dump(2, ' ', false, ojson::error_handler_t::replace) + "\n";
}

std::optional<AmpRecipe> recipeFromJson(const std::string& text, std::string* error, const BlockCatalogue& catalogue) {
    const auto bad = [&](const std::string& message) -> std::optional<AmpRecipe> {
        if (error) *error = message;
        return std::nullopt;
    };
    try {
        const ojson j = ojson::parse(text, nullptr, false);
        if (j.is_discarded()) return bad("The file is not valid JSON.");
        if (!j.is_object()) return bad("The file is not an amp recipe (expected a JSON object).");

        const ojson& fmt = field(j, "format");
        if (!fmt.is_number_integer() || fmt.get<long long>() != kFormat)
            return bad("The file has \"format\" " + (fmt.is_number() || fmt.is_string() ? fmt.dump() : std::string("of the wrong type")) +
                       "; this version reads format 1 only.");

        AmpRecipe r;
        r.id = stringField(j, "id");
        r.name = stringField(j, "name");
        r.colour = stringField(j, "colour");
        r.nextInstance = intField(j, "nextInstance");

        const ojson& blocks = field(j, "blocks");
        if (!blocks.is_array()) fail("the key \"blocks\" must be a list");
        for (const ojson& b : blocks) {
            if (!b.is_object()) fail("every entry of \"blocks\" must be an object");
            BlockInstance bi;
            bi.instance = stringField(b, "instance");
            bi.kind = stringField(b, "kind");
            bi.variant = stringField(b, "variant");
            bi.version = intField(b, "version");
            // Read tolerantly: missing (a recipe from before), not a bool, or on a block that is not a gain stage: a stage on a knob.
            if (const auto f = b.find("fixedGain"); f != b.end() && f->is_boolean() && bi.kind == "gain") bi.fixedGain = f->get<bool>();
            if (!catalogue.find(bi.kind, bi.variant, bi.version))
                return bad("block " + bi.instance + ": " + bi.kind + "/" + bi.variant + " version " + std::to_string(bi.version) +
                           " is not available");
            r.blocks.push_back(std::move(bi));
        }

        const ojson& factors = field(j, "partFactors");
        if (!factors.is_object()) fail("the key \"partFactors\" must be an object");
        for (auto it = factors.begin(); it != factors.end(); ++it) {
            if (!it.value().is_number()) fail("the part factor \"" + it.key() + "\" must be a number");
            const double f = it.value().get<double>();
            if (!std::isfinite(f) || f < kMinPartFactor || f > kMaxPartFactor)
                return bad("The part factor of " + it.key() + " is " + it.value().dump() + "; it must be from 0.1 to 10.");
            r.partFactors[it.key()] = f;
        }
        return r;
    } catch (const ParseError& e) {
        return bad("The file is not a valid amp recipe: " + e.message + ".");
    } catch (const std::exception&) {
        return bad("The file is not a valid amp recipe.");
    }
}

std::string newAmpId() {
    std::random_device rd;
    std::mt19937_64 rng((static_cast<std::uint64_t>(rd()) << 32) ^ rd());
    std::uint64_t hi = rng(), lo = rng();
    hi = (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;  // version 4
    lo = (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;  // variant 10xx
    static const char* const hex = "0123456789abcdef";
    std::string s;
    const auto put = [&](std::uint64_t v, int nibbles) {
        for (int i = nibbles - 1; i >= 0; --i) s += hex[(v >> (4 * i)) & 0xF];
    };
    put(hi >> 32, 8);
    s += '-';
    put(hi >> 16, 4);
    s += '-';
    put(hi, 4);
    s += '-';
    put(lo >> 48, 4);
    s += '-';
    put(lo, 12);
    return s;
}

AmpLibrary::AmpLibrary(fs::path folder) : folder_(std::move(folder)) {}

namespace {

// The files that read as recipes; the others go to *problems (when given) with the reason.
std::vector<Found> scan(const fs::path& folder, std::vector<LibraryProblem>* problems = nullptr) {
    std::vector<Found> out;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return out;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2) || it->path().extension() != ".sasamp") continue;
        const auto text = readText(it->path());
        if (!text) {
            if (problems) problems->push_back({it->path(), "The file could not be opened."});
            continue;
        }
        std::string why;
        auto recipe = recipeFromJson(*text, &why);
        if (!recipe) {
            if (problems) problems->push_back({it->path(), why});
            continue;
        }
        out.push_back({{recipe->id, recipe->name, it->path()}, std::move(*recipe)});
    }
    return out;
}

void sortEntries(std::vector<LibraryEntry>& v) {
    std::sort(v.begin(), v.end(), [](const LibraryEntry& a, const LibraryEntry& b) { return a.name != b.name ? a.name < b.name : a.id < b.id; });
}

}  // namespace

std::vector<LibraryEntry> AmpLibrary::list() const {
    std::vector<LibraryEntry> out;
    for (auto& f : scan(folder_)) out.push_back(std::move(f.entry));
    sortEntries(out);
    return out;
}

LibraryScan AmpLibrary::listWithProblems() const {
    LibraryScan s;
    for (auto& f : scan(folder_, &s.problems)) s.entries.push_back(std::move(f.entry));
    sortEntries(s.entries);
    std::sort(s.problems.begin(), s.problems.end(), [](const LibraryProblem& a, const LibraryProblem& b) { return a.path < b.path; });
    return s;
}

std::string AmpLibrary::fingerprint() const {
    std::vector<std::string> files;
    std::error_code ec;
    if (!fs::is_directory(folder_, ec)) return {};
    for (fs::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2) || it->path().extension() != ".sasamp") continue;
        const auto size = it->file_size(e2);
        const auto time = it->last_write_time(e2).time_since_epoch().count();
        files.push_back(utf8Of(it->path().filename()) + "|" + std::to_string(size) + "|" + std::to_string(time));
    }
    std::sort(files.begin(), files.end());  // the directory's order is not guaranteed
    std::string out = "dir";
    for (const auto& f : files) out += "\n" + f;
    return out;
}

bool recipeIsSavable(const AmpRecipe& recipe, std::string* why) {
    for (const auto& [name, f] : recipe.partFactors)
        if (!std::isfinite(f)) {
            if (why) *why = "The part factor of " + name + " is not a finite number, so the amp could not be read back.";
            return false;
        } else if (f < kMinPartFactor || f > kMaxPartFactor) {
            if (why) *why = "The part factor of " + name + " is outside 0.1 to 10, so the amp could not be read back.";
            return false;
        }
    return true;
}

AmpLibrary::SaveResult AmpLibrary::save(const AmpRecipe& recipe, bool replaceSameName, std::string* error) {
    if (std::string why; !recipeIsSavable(recipe, &why)) {
        if (error) *error = why;
        return SaveResult::WriteFailed;
    }
    const auto found = scan(folder_);
    fs::path target;
    for (const auto& f : found)
        if (f.entry.id == recipe.id) {
            target = f.entry.path;
            break;
        }
    if (target.empty()) {
        for (const auto& f : found)
            if (f.entry.name == recipe.name) {
                if (!replaceSameName) return SaveResult::NameTaken;
                target = f.entry.path;
                break;
            }
    }

    std::error_code ec;
    if (target.empty()) {
        fs::create_directories(folder_, ec);
        if (ec) {
            if (error) *error = "Could not create the amp library folder: " + ec.message();
            return SaveResult::WriteFailed;
        }
        const std::string base = sanitiseFileName(recipe.name);
        for (int n = 1; n < 10000; ++n) {
            const fs::path candidate = folder_ / pathFromUtf8(n == 1 ? base + ".sasamp" : base + " (" + std::to_string(n) + ").sasamp");
            if (!fs::exists(candidate, ec)) {
                target = candidate;
                break;
            }
        }
        if (target.empty()) {
            if (error) *error = "Too many amps with the same file name.";
            return SaveResult::WriteFailed;
        }
    }

    fs::path temp = target;
    temp += ".tmp";
    const auto failWrite = [&](const std::string& why) {
        std::error_code ignore;
        fs::remove(temp, ignore);
        if (error) *error = why;
        return SaveResult::WriteFailed;
    };
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return failWrite("Could not write " + utf8Of(temp.filename()) + " in the amp library folder.");
        out << recipeToJson(recipe);
        out.flush();
        if (!out) return failWrite("Could not write " + utf8Of(temp.filename()) + " (disk full or locked?).");
    }
    fs::rename(temp, target, ec);
    if (ec) return failWrite("Could not replace " + utf8Of(target.filename()) + ": " + ec.message());
    return SaveResult::Saved;
}

std::optional<AmpRecipe> AmpLibrary::load(const std::string& id, std::string* error) const {
    const auto fail = [&](const std::string& message) -> std::optional<AmpRecipe> {
        if (error) *error = message;
        return std::nullopt;
    };
    std::error_code ec;
    if (!fs::is_directory(folder_, ec)) return fail("The amp library folder does not exist yet.");

    // The id is inside the file, so open each file; a file that does not parse is reported only if its text names this id.
    std::string lastProblem;
    for (fs::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2) || it->path().extension() != ".sasamp") continue;
        const auto text = readText(it->path());
        if (!text) continue;
        std::string problem;
        const auto recipe = recipeFromJson(*text, &problem);
        if (recipe) {
            if (recipe->id == id) return recipe;
        } else if (text->find(id) != std::string::npos) {
            lastProblem = utf8Of(it->path().filename()) + ": " + problem;
        }
    }
    if (!lastProblem.empty()) return fail(lastProblem);
    return fail("No amp with id " + id + " in the library.");
}

fs::path AmpLibrary::defaultFolder() {
    if (const std::string env = envVar("SAS_LIBRARY_DIR"); !env.empty()) return pathFromUtf8(env);
    fs::path documents;
#ifdef _WIN32
    PWSTR known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &known)) && known) documents = fs::path(known);
    if (known) CoTaskMemFree(known);
#endif
    if (documents.empty()) {
        std::string home = envVar("HOME");
        if (home.empty()) home = envVar("USERPROFILE");
        documents = (home.empty() ? fs::path(".") : pathFromUtf8(home)) / "Documents";
    }
    return documents / "Schematic Amp Sim" / "Amps";
}

}  // namespace sas
