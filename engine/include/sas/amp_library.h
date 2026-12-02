#pragma once
// Amp recipes as .sasamp files (pretty-printed JSON, "format": 1) and the folder that holds the player's amps.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "sas/amp_blocks.h"
#include "sas/amp_builder.h"

namespace sas {

// Deterministic: the same recipe gives byte-identical text (fixed key order, part factors sorted by name).
std::string recipeToJson(const AmpRecipe& recipe);

// Never throws. nullopt + a plain-English message for corrupt JSON, a missing or wrong-typed key, a format other than 1, a block that
// `catalogue` does not have, or a part factor that is not a number from kMinPartFactor to kMaxPartFactor. Unknown extra keys are ignored.
std::optional<AmpRecipe> recipeFromJson(const std::string& text, std::string* error, const BlockCatalogue& catalogue = embeddedBlocks());

// The range of a component edit (a factor on the value drawn): what the plugin plays (its Circuit page offers no more), and what a recipe
// may hold.
constexpr double kMinPartFactor = 0.1, kMaxPartFactor = 10.0;

// false (with the reason in *why) for a recipe that would not read back: a NaN or infinite part factor (JSON has no such number), or one
// outside kMinPartFactor .. kMaxPartFactor.
// recipeToJson does not check; AmpLibrary::save does.
bool recipeIsSavable(const AmpRecipe& recipe, std::string* why);

// A random UUID v4, lowercase hex with dashes.
std::string newAmpId();

struct LibraryEntry {
    std::string id, name;
    std::filesystem::path path;
};

// A .sasamp file of the folder that cannot be used, with the reason (recipeFromJson's message, which names an unavailable block).
struct LibraryProblem {
    std::filesystem::path path;
    std::string reason;
};

struct LibraryScan {
    std::vector<LibraryEntry> entries;     // as list() gives them
    std::vector<LibraryProblem> problems;  // the files list() leaves out, by path
};

class AmpLibrary {
public:
    explicit AmpLibrary(std::filesystem::path folder);  // the folder is created on the first save

    // Sorted by name then id; files that fail to parse (or name an unavailable block) are left out.
    std::vector<LibraryEntry> list() const;
    // The same, with the files left out and why.
    LibraryScan listWithProblems() const;
    // What the folder holds, without reading any file: the .sasamp files' names, sizes and write times. It changes when a file is added,
    // removed or written; empty when the folder does not exist.
    std::string fingerprint() const;

    enum class SaveResult { Saved, NameTaken, WriteFailed };
    // Same id: overwrites that id's file (keeping its file name). Same name, other id: NameTaken, unless replaceSameName (then that file's
    // content is replaced, keeping its file name). Otherwise a new file named after the amp.
    // WriteFailed also covers a recipe with a non-finite part factor (see recipeIsSavable); `error` gets the reason. The write goes to
    // "<file>.tmp" and is renamed over the target, so a failed save leaves the previous file as it was.
    SaveResult save(const AmpRecipe& recipe, bool replaceSameName, std::string* error = nullptr);

    std::optional<AmpRecipe> load(const std::string& id, std::string* error) const;

    // $SAS_LIBRARY_DIR if set, else Documents/Schematic Amp Sim/Amps.
    static std::filesystem::path defaultFolder();

private:
    std::filesystem::path folder_;
};

}  // namespace sas
