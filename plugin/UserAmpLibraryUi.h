#pragma once
// "My amps" in the plugin (docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Library" and "Projects"): the player's library
// (sas::AmpLibrary on AmpLibrary::defaultFolder(), which honours SAS_LIBRARY_DIR) as the editor's amp list and the Builder page use it.
// A library amp and a project's copy of it are linked by the recipe's id: choosing a library amp that a slot already holds selects that
// slot (the project's copy, edits and all); otherwise it is loaded into an empty slot. A slot that holds an amp is never overwritten.
// Message-thread calls.

#include <juce_core/juce_core.h>
#include <string>
#include <vector>

#include "sas/amp_library.h"

class SasProcessor;

namespace UserAmpLibraryUi {

sas::AmpLibrary library();  // on AmpLibrary::defaultFolder()

// The library as the editor and the Builder page show it (one read, shared): its amps and the files it cannot use, with why. It is read
// again only when the folder changed (AmpLibrary::fingerprint: names, sizes and times, no file opened), or when asked to.
class LibraryView {
public:
    // Reads the library if the folder changed since the last read (always when `force`). True when what it shows changed.
    bool update(bool force = false);
    const std::vector<sas::LibraryEntry>& entries() const { return scan_.entries; }
    const std::vector<sas::LibraryProblem>& problems() const { return scan_.problems; }
    bool has(const std::string& id) const;
    // "Could not read from My amps: <file>: <reason>", one line per file (translated prefix); empty when every file reads.
    juce::String problemsText() const;

private:
    sas::LibraryScan scan_;
    std::string folder_, fingerprint_;
    bool read_ = false;
};

int slotHolding(const SasProcessor& p, const std::string& id);  // the user slot whose recipe has that id, -1 for none
// Where a library amp goes: the user slot selected in lane A if it is empty, else the first empty slot, -1 when every slot holds an amp.
int freeSlot(const SasProcessor& p);
// A library amp can be chosen when a slot holds it already or one is free.
bool canChoose(const SasProcessor& p, const std::string& id);
// Chooses the library amp `id` in lane A (see above). The slot selected, or -1 with the reason in *message (translated): every slot in use,
// or the file could not be read (with load's reason).
int choose(SasProcessor& p, const std::string& id, juce::String* message);
// The amp of a user slot in lane A, as the amp list chooses an amp (the new amp comes with its own tubes).
void selectInLaneA(SasProcessor& p, int slot);
// The name "Save as new" gives a copy of `name`: "<name> (n)" with the smallest n >= 2 that no amp of `entries` has.
std::string nameForCopy(const std::vector<sas::LibraryEntry>& entries, const std::string& name);

juce::StringArray strings();  // the texts shown by the editor's My amps rows and its preset notes on user amps (the keys of tr)

}  // namespace UserAmpLibraryUi
