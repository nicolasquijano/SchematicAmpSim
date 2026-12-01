#pragma once
// The player's own amps in the processor's user slots (docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Plugin side"): the recipe
// each slot holds, and the background service that builds and validates it.
//
// A recipe set in a slot is built and validated on the service's own thread (validateAmp takes about a second and cannot be stopped). A
// newer recipe for the same slot, or emptying the slot, supersedes a build still in flight: its result is thrown away when it finishes.
// Finished builds wait in the service until the message thread takes them (takeFinished), so the amp of a slot is only ever replaced on the
// message thread, where the editor reads the amps.

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "sas/amp_builder.h"
#include "sas/amp_def.h"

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
    ~UserAmps();  // waits for a build in flight (at most a few seconds)

    // A small amp that passes validation: high input, one normal gain stage, Marshall stack, master volume, long-tail inverter, four EL34.
    // A new id every call.
    static sas::AmpRecipe defaultRecipe();
    // What an empty slot plays: the default recipe, built once, with the level and meter scales its validation measured; id "user_slot_<n>"
    // and name "User amp <n>" (n from 1).
    static sas::AmpDef emptySlotDef(int slot);

    // Message thread.
    void set(int slot, const sas::AmpRecipe& recipe);  // Building
    void clear(int slot);                              // Empty
    std::optional<sas::AmpRecipe> recipe(int slot) const;  // the newest recipe set in the slot
    UserAmpStatus status(int slot) const;
    // The Circuit page's drawings of the amp the slot plays (the default amp's while it has none of its own).
    sas::AmpDrawings drawings(int slot) const;

    // A build that passed and is still the newest of its slot: the amp to put in the slot, and the component edits of its recipe.
    struct Passed {
        int slot = 0;
        sas::AmpDef def;
        std::map<std::string, double> partFactors;
    };
    // Message thread: the slots whose build finished become Ready or Failed; returns the amps that passed.
    std::vector<Passed> takeFinished();

private:
    struct Result {
        bool ok = false;
        std::vector<std::string> reasons;
        sas::AmpDef def;
        sas::AmpDrawings drawings;
        std::map<std::string, double> partFactors;
    };
    struct Slot {
        std::optional<sas::AmpRecipe> recipe;
        UserAmpStatus status;
        std::optional<sas::AmpDrawings> drawings;  // of the last build that passed
        std::uint64_t generation = 0;               // bumped by every set / clear: a result of an older generation is stale
        std::optional<sas::AmpRecipe> job;          // waiting for the service
        std::optional<Result> done;                 // finished, waiting for takeFinished
    };

    void run();
    // Builds and validates; nullopt when the job went stale on the way.
    static std::optional<Result> buildAndValidate(const sas::AmpRecipe& recipe, const std::function<bool()>& stale);

    std::function<void()> onFinished_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false;
    std::array<Slot, kSlots> slots_;
    std::thread worker_;  // last: started once everything above exists
};
