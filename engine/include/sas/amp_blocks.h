#pragma once
// The catalogue of blocks a player builds an amp from: one folder per variant (blocks/<kind>/<id>[@version]/), see the amp builder design.

#include <map>
#include <string>
#include <vector>

namespace sas {

struct BlockKnobDef {
    std::string role;  // "gain" | "bass" | "middle" | "treble" | "master" | "presence"
};

struct BlockVariantDef {
    std::string kind, id, label;  // kind: input | gain | follower | stack | master | pi | power
    int version = 1;
    std::string in, out;  // node names of the fragment
    std::vector<BlockKnobDef> knobs;
    double supplyMilliamps = 0;
    std::string fragment, inputLoad, tileSvg;  // fragment.net, the linear load this block puts on the previous out node, tile.svg
};

class BlockCatalogue {
public:
    // version 0 = the latest one. nullptr if there is no such variant.
    const BlockVariantDef* find(const std::string& kind, const std::string& id, int version) const;
    // The latest version of every variant of `kind`, by id.
    std::vector<const BlockVariantDef*> variants(const std::string& kind) const;
    void add(BlockVariantDef v);  // throws std::runtime_error when the catalogue has that kind, id and version already

private:
    std::vector<BlockVariantDef> all_;
};

// Reads one block folder. `folder` is "<kind>/<id>" or "<kind>/<id>@<version>", `files` its file name -> content.
// Throws std::runtime_error naming the key or file that is missing or malformed.
BlockVariantDef loadBlockVariant(const std::string& folder, const std::map<std::string, std::string>& files);

// The blocks compiled into the binary (blocks/), loaded once.
const BlockCatalogue& embeddedBlocks();

}  // namespace sas
