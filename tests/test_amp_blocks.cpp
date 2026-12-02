#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

#include "sas/amp_blocks.h"
#include "sas/embedded_blocks.h"

using namespace sas;

TEST_CASE("block catalogue loads the embedded variants") {
    const BlockCatalogue& c = embeddedBlocks();
    const BlockVariantDef* v = c.find("input", "high", 0);
    REQUIRE(v != nullptr);
    CHECK(v->in == "in");
    CHECK(v->fragment.find("R ") != std::string::npos);
    CHECK(c.find("input", "nope", 0) == nullptr);
    CHECK(c.variants("input").size() >= 1);
}

TEST_CASE("block catalogue keeps the latest version and names a missing key") {
    BlockCatalogue c;
    BlockVariantDef a;
    a.kind = "gain";
    a.id = "x";
    a.version = 1;
    BlockVariantDef b = a;
    b.version = 2;
    c.add(a);
    c.add(b);
    CHECK(c.find("gain", "x", 0)->version == 2);
    CHECK(c.find("gain", "x", 1)->version == 1);
    CHECK(c.variants("gain").size() == 1);

    const std::map<std::string, std::string> files = {{"block.json", R"({"label":"L","out":"o","knobs":[]})"},
                                                       {"fragment.net", "R $R1 a b 1k\n"}, {"tile.svg", "<svg/>"}};
    try {
        loadBlockVariant("gain/x@2", files);
        FAIL("a missing key must throw");
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("'in'") != std::string::npos);
    }
}

TEST_CASE("a fragment under 16000 bytes") {
    for (const char* kind : {"input", "gain", "follower", "stack", "master", "pi", "power"})
        for (const BlockVariantDef* v : embeddedBlocks().variants(kind)) {
            CHECK(v->fragment.size() < 16000);
            CHECK(v->inputLoad.size() < 16000);
            CHECK(v->tileSvg.size() < 16000);
        }
}

TEST_CASE("a block catalogue refuses a second block with the same kind, id and version") {
    BlockCatalogue c;
    BlockVariantDef a;
    a.kind = "gain";
    a.id = "x";
    a.version = 1;
    c.add(a);
    CHECK_THROWS_AS(c.add(a), std::runtime_error);
    BlockVariantDef b = a;
    b.version = 2;
    CHECK_NOTHROW(c.add(b));
    BlockVariantDef other = a;
    other.kind = "stack";
    CHECK_NOTHROW(c.add(other));
}

namespace {

// FNV-1a over every file of a block folder, by name (carriage returns left out, so a checkout with CRLF line ends hashes the same).
std::string blockHash(const std::map<std::string, std::string>& files) {
    std::uint64_t h = 1469598103934665603ULL;
    auto eat = [&](const std::string& s) {
        for (char c : s) {
            if (c == '\r') continue;
            h ^= static_cast<unsigned char>(c);
            h *= 1099511628211ULL;
        }
        h ^= 0xffu;
        h *= 1099511628211ULL;
    };
    for (const auto& [name, content] : files) {
        eat(name);
        eat(content);
    }
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

}  // namespace

// A released block is frozen: user amps in projects and in My amps name it by kind, id and version and must sound the same. A hash that
// changed means a released block was edited: undo that, and make a new version folder (blocks/<kind>/<id>@<n+1>) instead; never edit a
// released one. A new block (or a new version) is added to the table with the hash the failure prints.
TEST_CASE("released blocks never change") {
    const std::map<std::string, std::string> golden = {
        {"follower/cf@1", "3b4048489bc32764"},     {"gain/cold@1", "fbec843fcaee43c3"},       {"gain/diodes@1", "feed8d03f4ae2d4d"},
        {"gain/hot@1", "d3db02ccfbbc5078"},        {"gain/normal@1", "39db385feadd0bda"},     {"input/high@1", "85f8d399a7ae0a02"},
        {"input/low@1", "ffe5cedfa5249fb8"},       {"master/none@1", "cb814f94c6c74c40"},     {"master/volume@1", "ef6b0f81bf485552"},
        {"pi/cathodyne@1", "21acb7cc5d8ad07f"},    {"pi/longtail@1", "7e49a20c5e2efd71"},     {"power/6l6gcx2@1", "5498a1ed99a18d82"},
        {"power/6l6gcx4@1", "1000713364e6146e"},   {"power/6v6x2@1", "ae30f4e1b298d546"},     {"power/el34x2@1", "c43042b5c55d90fe"},
        {"power/el34x4@1", "e3c1eb231832afbe"},    {"power/el84x2@1", "8381f619c584761d"},    {"power/el84x4@1", "b9377c1026c55a13"},
        {"power/kt88x2@1", "a0c00a14184a805e"},    {"power/kt88x4@1", "176159a2c831f310"},    {"stack/baxandall@1", "b5e2111097ab4697"},
        {"stack/fender@1", "b843a631043a134b"},    {"stack/hiwatt@1", "8af1539590064026"},    {"stack/marshall@1", "d7ab945dfb599f86"},
        {"stack/vox@1", "8c627060c89fae3a"},
    };
    std::set<std::string> seen;
    for (const auto& [folder, files] : embeddedBlockFiles()) {
        const BlockVariantDef v = loadBlockVariant(folder, files);
        const std::string key = v.kind + "/" + v.id + "@" + std::to_string(v.version);
        INFO(key << " (folder " << folder << "): hash " << blockHash(files));
        CHECK(seen.insert(key).second);
        const auto it = golden.find(key);
        if (it == golden.end()) {
            FAIL_CHECK("not in the table: {\"" << key << "\", \"" << blockHash(files) << "\"},");
            continue;
        }
        CHECK(it->second == blockHash(files));
    }
    CHECK(seen.size() == golden.size());
}
