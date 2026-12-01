#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

#include "sas/amp_blocks.h"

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
