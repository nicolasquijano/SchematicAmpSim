#include "UserAmpLibraryUi.h"

#include <algorithm>

#include "I18n.h"
#include "PluginProcessor.h"

namespace UserAmpLibraryUi {

sas::AmpLibrary library() { return sas::AmpLibrary(sas::AmpLibrary::defaultFolder()); }

int slotHolding(const SasProcessor& p, const std::string& id) {
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (const auto r = p.userRecipe(s); r && r->id == id) return s;
    return -1;
}

int freeSlot(const SasProcessor& p) {
    const int amp = p.selectedAmpIndex();
    if (p.isUserAmp(amp) && !p.userRecipe(amp - p.userSlotFirst())) return amp - p.userSlotFirst();
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (!p.userRecipe(s)) return s;
    return -1;
}

bool canChoose(const SasProcessor& p, const std::string& id) { return slotHolding(p, id) >= 0 || freeSlot(p) >= 0; }

void selectInLaneA(SasProcessor& p, int slot) {
    const int amp = p.userSlotFirst() + slot;
    if (amp == p.selectedAmpIndex()) return;
    if (auto* param = p.apvts.getParameter(ids::amp)) {
        param->beginChangeGesture();
        param->setValueNotifyingHost(param->convertTo0to1(float(amp)));
        param->endChangeGesture();
    }
    p.resetTubes(0);
}

int choose(SasProcessor& p, const std::string& id, juce::String* message) {
    // Two slots with the same recipe would share one amp id: the slot that holds it already is the one chosen, with the project's edits.
    if (const int held = slotHolding(p, id); held >= 0) {
        selectInLaneA(p, held);
        return held;
    }
    const int target = freeSlot(p);
    if (target < 0) {
        if (message) *message = tr("All user amp slots are in use.");
        return -1;
    }
    std::string error;
    const auto recipe = library().load(id, &error);
    if (!recipe) {
        if (message) *message = tr("Could not load from My amps:") + " " + juce::String::fromUTF8(error.c_str());
        return -1;
    }
    p.setUserRecipe(target, *recipe);
    selectInLaneA(p, target);
    return target;
}

std::string nameForCopy(const std::vector<sas::LibraryEntry>& entries, const std::string& name) {
    for (int n = 2;; ++n) {
        const std::string candidate = name + " (" + std::to_string(n) + ")";
        if (std::none_of(entries.begin(), entries.end(), [&](const sas::LibraryEntry& e) { return e.name == candidate; })) return candidate;
    }
}

juce::StringArray strings() { return {"My amps", "Could not load from My amps:"}; }

}  // namespace UserAmpLibraryUi
