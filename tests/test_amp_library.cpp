#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "sas/amp_library.h"

using namespace sas;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("sas_library_test_" + newAmpId());
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

AmpRecipe realRecipe() {
    AmpRecipe r;
    r.id = "6f1c2d4e-0000-4000-8000-000000000001";
    r.name = "My \"odd\" amp \xC3\xA9";
    r.colour = "#c08040";
    r.blocks = {{"I1", "input", "high", 1},    {"G1", "gain", "normal", 1}, {"G2", "gain", "hot", 1},       {"S1", "stack", "marshall", 1},
                {"M1", "master", "volume", 1}, {"PI1", "pi", "longtail", 1}, {"P1", "power", "el34x4", 1}};
    r.partFactors = {{"G2_RP", 1.1}, {"G1_CK", 0.1}, {"S1_C10", 0.30000000000000004}};
    r.nextInstance = 8;
    return r;
}

AmpRecipe simple(const std::string& id, const std::string& name) {
    AmpRecipe r = realRecipe();
    r.id = id;
    r.name = name;
    return r;
}

void writeFile(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary) << text;
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// The recipe's JSON with the first occurrence of `from` replaced.
std::string mutated(const AmpRecipe& r, const std::string& from, const std::string& to) {
    std::string t = recipeToJson(r);
    const auto at = t.find(from);
    REQUIRE(at != std::string::npos);
    return t.replace(at, from.size(), to);
}

}  // namespace

TEST_CASE("a recipe survives JSON and rebuilds byte for byte") {
    const BlockCatalogue& cat = embeddedBlocks();
    const AmpRecipe recipe = realRecipe();
    const AmpBuildResult a = buildAmp(recipe, cat);
    INFO(a.error);
    REQUIRE(a.ok);

    const std::string text = recipeToJson(recipe);
    CHECK(text == recipeToJson(recipe));
    std::string error;
    const auto back = recipeFromJson(text, &error);
    INFO(error);
    REQUIRE(back.has_value());
    CHECK(back->id == recipe.id);
    CHECK(back->name == recipe.name);
    CHECK(back->colour == recipe.colour);
    CHECK(back->nextInstance == recipe.nextInstance);
    CHECK(back->partFactors == recipe.partFactors);
    REQUIRE(back->blocks.size() == recipe.blocks.size());
    CHECK(recipeToJson(*back) == text);

    const AmpBuildResult b = buildAmp(*back, cat);
    REQUIRE(b.ok);
    CHECK(b.files == a.files);
    CHECK(b.ampJson == a.ampJson);
    CHECK(buildAmp(recipe, cat).ampJson == a.ampJson);
    CHECK(text.find("\"format\": 1") != std::string::npos);
}

TEST_CASE("a corrupt library file is skipped and reported") {
    TempDir dir;
    AmpLibrary lib(dir.path);
    const AmpRecipe good = simple("11111111-1111-4111-8111-111111111111", "Good");
    REQUIRE(lib.save(good, false) == AmpLibrary::SaveResult::Saved);

    struct Bad {
        std::string id, file, text, expect;
    };
    const AmpRecipe ghost = simple("22222222-2222-4222-8222-222222222222", "Ghost");
    const AmpRecipe v99 = simple("33333333-3333-4333-8333-333333333333", "V99");
    const AmpRecipe nokey = simple("44444444-4444-4444-8444-444444444444", "NoKey");
    const AmpRecipe wrong = simple("55555555-5555-4555-8555-555555555555", "Wrong");
    const std::vector<Bad> bad = {
        {"", "garbage.sasamp", "this is { not json", "not valid JSON"},
        {ghost.id, "ghost.sasamp", mutated(ghost, "\"normal\"", "\"ghost\""), "gain/ghost"},
        {v99.id, "v99.sasamp", mutated(v99, "\"version\": 1", "\"version\": 99"), "version 99"},
        {nokey.id, "nokey.sasamp", mutated(nokey, "\"colour\"", "\"colourX\""), "colour"},
        {wrong.id, "wrong.sasamp", mutated(wrong, "\"nextInstance\": 8", "\"nextInstance\": \"eight\""), "nextInstance"},
    };
    for (const auto& b : bad) writeFile(dir.path / b.file, b.text);

    const auto entries = lib.list();
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].id == good.id);
    CHECK(entries[0].name == "Good");

    std::string error;
    CHECK(lib.load(good.id, &error).has_value());
    for (const auto& b : bad) {
        INFO(b.file);
        error.clear();
        const auto got = recipeFromJson(b.text, &error);
        CHECK_FALSE(got.has_value());
        CHECK(error.find(b.expect) != std::string::npos);
        CHECK(error.find("json.exception") == std::string::npos);
        if (!b.id.empty()) {
            error.clear();
            CHECK_FALSE(lib.load(b.id, &error).has_value());
            CHECK(error.find(b.expect) != std::string::npos);
        }
    }
    error.clear();
    CHECK_FALSE(lib.load("99999999-9999-4999-8999-999999999999", &error).has_value());
    CHECK_FALSE(error.empty());

    // The unavailable block is named with its instance.
    recipeFromJson(bad[1].text, &error);
    CHECK(error.find("block G1") != std::string::npos);
    CHECK(error.find("is not available") != std::string::npos);

    // A format other than 1 is refused; extra keys are ignored.
    CHECK_FALSE(recipeFromJson(mutated(good, "\"format\": 1", "\"format\": 2"), &error).has_value());
    CHECK(error.find("format") != std::string::npos);
    CHECK(recipeFromJson(mutated(good, "\"format\": 1,", "\"format\": 1, \"future\": [1, 2],"), &error).has_value());

    // listWithProblems: the same entries, and every file left out with its reason, by path.
    const auto scanned = lib.listWithProblems();
    REQUIRE(scanned.entries.size() == 1);
    CHECK(scanned.entries[0].id == good.id);
    REQUIRE(scanned.problems.size() == bad.size());
    for (std::size_t i = 1; i < scanned.problems.size(); ++i) CHECK(scanned.problems[i - 1].path < scanned.problems[i].path);
    for (const auto& b : bad) {
        INFO(b.file);
        const auto it = std::find_if(scanned.problems.begin(), scanned.problems.end(),
                                     [&](const LibraryProblem& p) { return p.path.filename() == fs::path(b.file); });
        REQUIRE(it != scanned.problems.end());
        CHECK(it->reason.find(b.expect) != std::string::npos);
    }
}

TEST_CASE("the library's fingerprint changes when a file is added, written or removed, and only then") {
    TempDir dir;
    AmpLibrary lib(dir.path / "Amps");
    CHECK(lib.fingerprint().empty());  // no folder yet
    AmpRecipe a = simple("11111111-1111-4111-8111-111111111111", "Alpha");
    REQUIRE(lib.save(a, false) == AmpLibrary::SaveResult::Saved);
    const std::string one = lib.fingerprint();
    CHECK_FALSE(one.empty());
    CHECK(lib.fingerprint() == one);  // reading does not change it
    (void)lib.list();
    CHECK(lib.fingerprint() == one);
    REQUIRE(lib.save(simple("22222222-2222-4222-8222-222222222222", "Beta"), false) == AmpLibrary::SaveResult::Saved);
    const std::string two = lib.fingerprint();
    CHECK(two != one);
    a.colour = "#123456789";  // a longer file
    REQUIRE(lib.save(a, false) == AmpLibrary::SaveResult::Saved);
    CHECK(lib.fingerprint() != two);
    const std::string three = lib.fingerprint();
    fs::remove(dir.path / "Amps" / "Beta.sasamp");
    CHECK(lib.fingerprint() != three);
}

TEST_CASE("saving a name that exists asks, an id that exists overwrites") {
    TempDir dir;
    AmpLibrary lib(dir.path / "sub" / "Amps");  // created on the first save
    CHECK_FALSE(fs::exists(dir.path / "sub"));
    CHECK(lib.list().empty());

    const AmpRecipe a = simple("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "Plexi");
    REQUIRE(lib.save(a, false) == AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.list().size() == 1);
    const fs::path aPath = lib.list()[0].path;
    CHECK(aPath.extension() == ".sasamp");

    // Another id with the same name asks.
    AmpRecipe b = simple("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", "Plexi");
    b.colour = "#112233";
    CHECK(lib.save(b, false) == AmpLibrary::SaveResult::NameTaken);
    CHECK(lib.list().size() == 1);
    CHECK(lib.load(a.id, nullptr)->colour == "#c08040");

    // The same id overwrites, and keeps its file after a rename.
    AmpRecipe a2 = a;
    a2.name = "Plexi Mk2";
    a2.colour = "#445566";
    REQUIRE(lib.save(a2, false) == AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.list().size() == 1);
    CHECK(lib.list()[0].path == aPath);
    CHECK(lib.list()[0].name == "Plexi Mk2");
    CHECK(lib.load(a.id, nullptr)->colour == "#445566");

    // replaceSameName: the other amp takes the file of the one it replaces.
    b.name = "Plexi Mk2";
    REQUIRE(lib.save(b, true) == AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.list().size() == 1);
    CHECK(lib.list()[0].id == b.id);
    CHECK(lib.list()[0].path == aPath);
    CHECK_FALSE(lib.load(a.id, nullptr).has_value());

    // Two different names that sanitise the same get different files.
    const AmpRecipe c = simple("cccccccc-cccc-4ccc-8ccc-cccccccccccc", "Lead: 1?");
    const AmpRecipe d = simple("dddddddd-dddd-4ddd-8ddd-dddddddddddd", "Lead* 1|");
    REQUIRE(lib.save(c, false) == AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.save(d, false) == AmpLibrary::SaveResult::Saved);
    const auto entries = lib.list();
    REQUIRE(entries.size() == 3);
    std::set<fs::path> paths;
    for (const auto& e : entries) {
        paths.insert(e.path);
        CHECK(e.path.filename().string().find_first_of("<>:\"/\\|?*") == std::string::npos);
    }
    CHECK(paths.size() == 3);
    CHECK(entries[0].name <= entries[1].name);
    CHECK(entries[1].name <= entries[2].name);
    CHECK(readFile(entries[0].path).find("\"format\": 1") != std::string::npos);

    // A folder that cannot be created is a result, not an exception.
    writeFile(dir.path / "afile", "x");
    AmpLibrary blocked(dir.path / "afile" / "Amps");
    CHECK(blocked.save(a, false) == AmpLibrary::SaveResult::WriteFailed);
}

TEST_CASE("amp ids are UUID v4 and the default folder honours SAS_LIBRARY_DIR") {
    std::set<std::string> seen;
    for (int i = 0; i < 20; ++i) {
        const std::string id = newAmpId();
        REQUIRE(id.size() == 36);
        for (int k = 0; k < 36; ++k) {
            if (k == 8 || k == 13 || k == 18 || k == 23)
                CHECK(id[k] == '-');
            else
                CHECK(((id[k] >= '0' && id[k] <= '9') || (id[k] >= 'a' && id[k] <= 'f')));
        }
        CHECK(id[14] == '4');
        CHECK(std::string("89ab").find(id[19]) != std::string::npos);
        seen.insert(id);
    }
    CHECK(seen.size() == 20);
    struct EnvGuard {  // sets SAS_LIBRARY_DIR for the test and puts the old value back
        std::string old;
        bool had = false;
        static void set(const char* v) {
#ifdef _WIN32
            _putenv_s("SAS_LIBRARY_DIR", v);
#else
            if (*v) setenv("SAS_LIBRARY_DIR", v, 1); else unsetenv("SAS_LIBRARY_DIR");
#endif
        }
        EnvGuard() {
            if (const char* e = std::getenv("SAS_LIBRARY_DIR")) { old = e; had = true; }
        }
        ~EnvGuard() { set(had ? old.c_str() : ""); }
    } guard;
    EnvGuard::set("sas_test_library_dir");
    CHECK(AmpLibrary::defaultFolder().generic_string().find("sas_test_library") != std::string::npos);
    EnvGuard::set("");
    CHECK(AmpLibrary::defaultFolder().generic_string().find("Schematic Amp Sim/Amps") != std::string::npos);
}

TEST_CASE("a failed save leaves the existing file untouched and no temp file stays") {
    TempDir dir;
    AmpLibrary lib(dir.path);
    const AmpRecipe a = simple("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "Keeper");
    REQUIRE(lib.save(a, false) == AmpLibrary::SaveResult::Saved);
    const fs::path file = lib.list()[0].path;
    const std::string before = readFile(file);
    for (const auto& e : fs::directory_iterator(dir.path)) CHECK(e.path().extension() == ".sasamp");

    // Block the temp file's path with a directory: the temp write fails, the old file must survive.
    fs::path blocker = file;
    blocker += ".tmp";
    fs::create_directory(blocker);
    AmpRecipe changed = a;
    changed.colour = "#010203";
    std::string error;
    CHECK(lib.save(changed, false, &error) == AmpLibrary::SaveResult::WriteFailed);
    CHECK_FALSE(error.empty());
    CHECK(readFile(file) == before);
    CHECK(lib.load(a.id, nullptr)->colour == "#c08040");
    fs::remove(blocker);

    // Once unblocked the save works and leaves no temp file.
    CHECK(lib.save(changed, false) == AmpLibrary::SaveResult::Saved);
    CHECK(lib.load(a.id, nullptr)->colour == "#010203");
    for (const auto& e : fs::directory_iterator(dir.path)) CHECK(e.path().extension() == ".sasamp");
}

TEST_CASE("a recipe with a non-finite part factor is refused and nothing is written") {
    TempDir dir;
    AmpLibrary lib(dir.path / "Amps");
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()}) {
        AmpRecipe r = simple("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee", "Broken");
        r.partFactors["G1_CK"] = bad;
        std::string why;
        CHECK_FALSE(recipeIsSavable(r, &why));
        CHECK(why.find("G1_CK") != std::string::npos);
        std::string error;
        CHECK(lib.save(r, false, &error) == AmpLibrary::SaveResult::WriteFailed);
        CHECK(error.find("G1_CK") != std::string::npos);
        CHECK(lib.list().empty());
        CHECK_FALSE(fs::exists(dir.path / "Amps"));
    }
    CHECK(recipeIsSavable(realRecipe(), nullptr));
}

TEST_CASE("amps with names outside the ANSI code page save, list, load, overwrite and rename") {
    TempDir dir;
    AmpLibrary lib(dir.path);
    const std::string kana = "\xE3\x82\xB2\xE3\x82\xA4\xE3\x83\xB3 \xE3\x82\xA2\xE3\x83\xB3\xE3\x83\x97";  // Japanese
    const std::string accents = "Gain Espa\xC3\xB1ol \xC3\xB1 \xF0\x9F\x8E\xB8";                            // accents and an emoji
    const AmpRecipe a = simple("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", kana);
    const AmpRecipe b = simple("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", accents);
    REQUIRE(lib.save(a, false) == AmpLibrary::SaveResult::Saved);
    REQUIRE(lib.save(b, false) == AmpLibrary::SaveResult::Saved);
    CHECK(lib.list().size() == 2);
    CHECK(lib.load(a.id, nullptr)->name == kana);
    CHECK(lib.load(b.id, nullptr)->name == accents);

    AmpRecipe a2 = a;
    a2.colour = "#010203";
    REQUIRE(lib.save(a2, false) == AmpLibrary::SaveResult::Saved);  // overwrite of the same id
    CHECK(lib.load(a.id, nullptr)->colour == "#010203");
    AmpRecipe renamed = a2;
    renamed.name = kana + " 2";
    REQUIRE(lib.save(renamed, false) == AmpLibrary::SaveResult::Saved);
    CHECK(lib.list().size() == 2);
    CHECK(lib.load(a.id, nullptr)->name == renamed.name);
    CHECK(lib.save(simple("cccccccc-cccc-4ccc-8ccc-cccccccccccc", accents), false) == AmpLibrary::SaveResult::NameTaken);
    for (const auto& e : fs::directory_iterator(dir.path)) CHECK(e.path().extension() == ".sasamp");
}

TEST_CASE("a part factor outside 0.1 to 10, or not finite, is refused on read and on save") {
    // The plugin plays only factors from 0.1 to 10 (SasProcessor's cleanPartFactors): a file holding another one is not read, with a reason.
    for (const std::string bad : {"0.05", "11", "-1"}) {
        INFO(bad);
        std::string why;
        CHECK_FALSE(recipeFromJson(mutated(realRecipe(), "1.1", bad), &why).has_value());
        CHECK(why.find("G2_RP") != std::string::npos);
    }
    // A number too big for a double: refused as well (the JSON reader does not take it).
    CHECK_FALSE(recipeFromJson(mutated(realRecipe(), "1.1", "1e999"), nullptr).has_value());
    for (const std::string good : {"0.1", "10", "1"}) {
        INFO(good);
        std::string why;
        const auto r = recipeFromJson(mutated(realRecipe(), "1.1", good), &why);
        INFO(why);
        CHECK(r.has_value());
    }
    AmpRecipe r = realRecipe();
    r.partFactors["G1_CK"] = 20.0;
    std::string why;
    CHECK_FALSE(recipeIsSavable(r, &why));
    CHECK(why.find("G1_CK") != std::string::npos);
}
