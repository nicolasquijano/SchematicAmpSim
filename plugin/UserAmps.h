#pragma once
// The player's own amps in the processor's user slots (docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Plugin side"): the recipe
// each slot holds, and the background service that builds and validates it.
//
// A recipe set in a slot is built and validated on the service's own thread (validateAmp takes about a second; it is stopped when the recipe
// goes stale or the service is torn down). A newer recipe for the same slot, or emptying the slot, supersedes a build still in flight:
// its result is thrown away.
// Finished builds wait in the service until the message thread takes them (takeFinished). A project restores each slot's last passing
// recipe with its stored measurements (restore + buildPassed), so it plays at once without a second validation.

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "sas/amp_builder.h"
#include "sas/amp_def.h"
#include "sas/amp_validate.h"

struct UserAmpStatus {
    // Empty: no recipe (the slot plays the default amp). Building: the newest recipe is being built and validated (the slot plays its last
    // amp that passed). Ready: the newest recipe passed and plays. Failed: it did not (`reasons` says why); the last amp that passed plays on.
    enum class State { Empty, Building, Ready, Failed } state = State::Empty;
    std::vector<std::string> reasons;
};

class UserAmps {
public:
    static constexpr int kSlots = 8;

    // `onFinished` is called on the service's thread when a build finished and waits to be taken (the processor triggers its async update).
    explicit UserAmps(std::function<void()> onFinished);
    ~UserAmps();  // stops a build or a check in flight (validateAmp is asked to stop) and waits for it: a fraction of a second

    // A small amp that passes validation: high input, one normal gain stage, Marshall stack, master volume, long-tail inverter, four EL34.
    // A new id every call.
    static sas::AmpRecipe defaultRecipe();
    // What an empty slot plays: the default recipe, built once, with the level and meter scales its validation measured; id "user_slot_<n>"
    // and name "User amp <n>" (n from 1).
    static sas::AmpDef emptySlotDef(int slot);

    // Any thread (the processor calls them from the message thread, and from setStateInformation).
    // Building. `mode`: the validation grid (Reduced for edits; see sas::ValidationMode). A result for an older recipe of the slot is never
    // installed nor shown: each set supersedes the one before (a build in flight finishes and is thrown away; only the newest waits behind it).
    void set(int slot, const sas::AmpRecipe& recipe, sas::ValidationMode mode = sas::ValidationMode::Reduced);
    void clear(int slot);                              // Empty (and forgets the last recipe that passed)
    std::optional<sas::AmpRecipe> recipe(int slot) const;  // the newest recipe set in the slot
    UserAmpStatus status(int slot) const;
    // The slot's newest recipe, with its edits, validated on the Full grid on the calling thread (seconds): Ready, or Failed with the
    // reasons; Empty when the slot holds none. Changes nothing in the slot.
    UserAmpStatus validateFull(int slot) const;
    // `recipe` validated on the Full grid on the calling thread: Ready, or Failed with the reasons.
    // `stop`: asked while it runs; when it says true the check ends at once, Failed ("the check was stopped").
    static UserAmpStatus validateRecipeFull(const sas::AmpRecipe& recipe, const std::function<bool()>& stop = {});
    // The same, on the service's checking thread (not the build thread: the slots keep building meanwhile), for "Save to My amps": `done`
    // gets the verdict there. Checks run one after the other. `check` replaces the validation (the tests force a verdict or a slow check).
    // The destructor stops the check running (a `check` given here runs to its end) and drops those still waiting: `done` is not called.
    // `done` gets Failed when the check throws.
    using FullCheck = std::function<UserAmpStatus(const sas::AmpRecipe&)>;
    void checkFullAsync(const sas::AmpRecipe& recipe, std::function<void(UserAmpStatus)> done, FullCheck check = {});
    // The Circuit page's drawings of the amp the slot plays (the default amp's while it has none of its own).
    sas::AmpDrawings drawings(int slot) const;

    // A build that passed and is still the newest of its slot: the amp to put in the slot, and the component edits of its recipe.
    struct Passed {
        int slot = 0;
        std::uint64_t generation = 0;  // install it only while current(slot, generation): a restore may have come since
        sas::AmpDef def;
        std::map<std::string, double> partFactors;
    };
    // Message thread: the slots whose build finished become Ready or Failed; returns the amps that passed.
    std::vector<Passed> takeFinished();
    bool current(int slot, std::uint64_t generation) const;

    // The last recipe of a slot that passed, with what its validation measured: what a project keeps so that it plays that amp again at once
    // when it is opened, without a second of validation per slot (and whatever the newest recipe did).
    struct Passing {
        sas::AmpRecipe recipe;
        double outputDb = 0.0;
        std::vector<double> probeFullScales;
    };
    std::optional<Passing> passing(int slot) const;
    // The amp of a recipe that passed before: built (fast) and given the stored measurements, not validated again. Throws std::runtime_error
    // when the recipe cannot be built or its meters are not the stored ones.
    static sas::AmpDef buildPassed(const Passing& passing);
    // A slot as a project left it (any thread): `passing` is what the slot plays (the caller installs buildPassed's amp), Ready; a `newest`
    // recipe that differs from it is built and validated in the background (Building, then Ready or Failed). Neither: Empty.
    void restore(int slot, const std::optional<Passing>& passing, const std::optional<sas::AmpRecipe>& newest);
    // A slot a project holds but this build cannot read (corrupt text, a block it does not have): Failed with `reason`, and the saved text
    // kept as it was, so saving the project again does not lose it. set / clear / restore forget it.
    void keepUnreadable(int slot, const std::string& reason, const std::string& savedText);
    std::string unreadableText(int slot) const;  // empty unless the slot is unreadable

private:
    struct Result {
        bool ok = false;
        std::vector<std::string> reasons;
        sas::AmpDef def;
        sas::AmpDrawings drawings;
        sas::AmpRecipe recipe;
    };
    struct Slot {
        std::optional<sas::AmpRecipe> recipe;
        UserAmpStatus status;
        std::optional<sas::AmpDrawings> drawings;  // of the last build that passed
        std::optional<Passing> passing;             // the last recipe that passed
        std::string unreadable;                     // the saved text of a slot that could not be read
        std::uint64_t generation = 0;               // bumped by every set / clear / restore: a result of an older generation is stale
        std::optional<sas::AmpRecipe> job;          // waiting for the service (only the newest: a set replaces it)
        sas::ValidationMode jobMode = sas::ValidationMode::Reduced;
        std::optional<Result> done;                 // finished, waiting for takeFinished
    };

    void run();
    // Builds and validates; nullopt when the job went stale on the way.
    static std::optional<Result> buildAndValidate(const sas::AmpRecipe& recipe, sas::ValidationMode mode, const std::function<bool()>& stale);

    std::function<void()> onFinished_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false;
    std::array<Slot, kSlots> slots_;
    // The checking thread's queue (its own lock: a check holds nothing while it runs).
    std::mutex checkMutex_;
    std::condition_variable checkWake_;
    bool checkQuit_ = false;
    std::deque<std::function<void()>> checks_;
    void runChecks();
    std::thread worker_;   // last: started once everything above exists
    std::thread checker_;
};
