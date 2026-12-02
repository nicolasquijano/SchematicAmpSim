#include "UserAmpLibraryUi.h"

#include <algorithm>

#include "I18n.h"
#include "PluginProcessor.h"

namespace UserAmpLibraryUi {

namespace {
juce::String pathText(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return juce::String::fromUTF8(reinterpret_cast<const char*>(u.data()), int(u.size()));
}
}  // namespace

sas::AmpLibrary library() { return sas::AmpLibrary(sas::AmpLibrary::defaultFolder()); }

bool LibraryView::update(bool force) {
    const auto folder = sas::AmpLibrary::defaultFolder();
    const sas::AmpLibrary lib(folder);
    const std::string where = pathText(folder).toStdString();
    std::string print = lib.fingerprint();
    if (read_ && !force && where == folder_ && print == fingerprint_) return false;  // nothing on disk changed: no file is read
    auto next = lib.listWithProblems();
    // A file written between the fingerprint and the read shows at the next look (its time moved on, so the fingerprint differs).
    const auto sameEntry = [](const sas::LibraryEntry& a, const sas::LibraryEntry& b) { return a.id == b.id && a.name == b.name && a.path == b.path; };
    const auto sameProblem = [](const sas::LibraryProblem& a, const sas::LibraryProblem& b) { return a.path == b.path && a.reason == b.reason; };
    const bool changed = !read_ ||
                         !std::equal(next.entries.begin(), next.entries.end(), scan_.entries.begin(), scan_.entries.end(), sameEntry) ||
                         !std::equal(next.problems.begin(), next.problems.end(), scan_.problems.begin(), scan_.problems.end(), sameProblem);
    scan_ = std::move(next);
    folder_ = where;
    fingerprint_ = std::move(print);
    read_ = true;
    return changed;
}

bool LibraryView::has(const std::string& id) const {
    return std::any_of(scan_.entries.begin(), scan_.entries.end(), [&](const sas::LibraryEntry& e) { return e.id == id; });
}

juce::String LibraryView::problemsText() const {
    juce::StringArray lines;
    for (const auto& p : scan_.problems)
        lines.add(pathText(p.path.filename()) + ": " + juce::String::fromUTF8(p.reason.c_str()));
    if (lines.isEmpty()) return {};
    return tr("Could not read from My amps:") + " " + lines.joinIntoString("\n");
}

int slotHolding(const SasProcessor& p, const std::string& id) {
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (const auto r = p.userRecipe(s); r && r->id == id) return s;
    return -1;
}

int freeSlot(const SasProcessor& p) {
    const int amp = p.selectedAmpIndex();
    if (p.isUserAmp(amp) && p.userSlotFree(amp - p.userSlotFirst())) return amp - p.userSlotFirst();
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (p.userSlotFree(s)) return s;  // an unreadable slot is not free: it keeps its saved text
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

juce::StringArray strings() {
    return {"My amps", "Could not load from My amps:", "Could not read from My amps:", "Not loaded from the preset (every user amp slot is in use):",
            "Could not read from the preset:"};
}

}  // namespace UserAmpLibraryUi
