#include "UserAmps.h"

#include <exception>
#include <stdexcept>
#include <utility>

#include "sas/amp_blocks.h"
#include "sas/amp_library.h"
#include "sas/amp_validate.h"
#include "sas/condition.h"

namespace {

// What validateAmp measured for the default recipe (the level trim and the scales of its meters V1 and OUT), so an empty slot is level
// matched without a second of validation in every new instance. The test "an empty user slot plays the default recipe, validated and level
// matched" checks them against a fresh validation: measure them again when it fails.
constexpr double kEmptyOutputDb = 46.48;
constexpr std::array<double, 2> kEmptyProbeFullScales{36.14, 10.0};

// The gain pots of a built amp, in the builder's order (validateAmp ignores the names the amp does not have).
const std::vector<std::string>& kGainKnobs = sas::builtGainSlots();

const sas::AmpDef& emptyBase() {
    static const sas::AmpDef def = [] {
        sas::AmpDef d = sas::loadBuiltAmp(sas::buildAmp(UserAmps::defaultRecipe(), sas::embeddedBlocks()));
        d.outputDb = kEmptyOutputDb;
        for (std::size_t i = 0; i < d.probes.size() && i < kEmptyProbeFullScales.size(); ++i) d.probes[i].fullScale = kEmptyProbeFullScales[i];
        return d;
    }();
    return def;
}

const sas::AmpDrawings& emptyDrawings() {
    static const sas::AmpDrawings drawings = sas::buildDrawings(UserAmps::defaultRecipe(), sas::embeddedBlocks());
    return drawings;
}

bool validSlot(int slot) { return slot >= 0 && slot < UserAmps::kSlots; }

}  // namespace

UserAmps::UserAmps(std::function<void()> onFinished) : onFinished_(std::move(onFinished)) {
    worker_ = std::thread([this] { run(); });
    checker_ = std::thread([this] { runChecks(); });
}

UserAmps::~UserAmps() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    {
        const std::lock_guard<std::mutex> lock(checkMutex_);
        checkQuit_ = true;
        checks_.clear();
    }
    wake_.notify_all();
    checkWake_.notify_all();
    worker_.join();
    checker_.join();
}

void UserAmps::checkFullAsync(const sas::AmpRecipe& recipe, std::function<void(UserAmpStatus)> done, FullCheck check) {
    {
        const std::lock_guard<std::mutex> lock(checkMutex_);
        if (checkQuit_) return;
        checks_.push_back([this, recipe, done = std::move(done), check = std::move(check)] {
            // The default check stops when the service is torn down (its verdict is then dropped: `done` is not called).
            const auto quitting = [this] {
                const std::lock_guard<std::mutex> lock(checkMutex_);
                return checkQuit_;
            };
            UserAmpStatus st;
            try {
                st = check ? check(recipe) : validateRecipeFull(recipe, quitting);
            } catch (const std::exception& e) {
                st = {UserAmpStatus::State::Failed, {std::string("the check failed: ") + e.what()}};
            } catch (...) {  // nothing may leave the checking thread (it would end the host)
                st = {UserAmpStatus::State::Failed, {"the check failed with an unknown error"}};
            }
            if (quitting()) return;
            if (done) done(std::move(st));
        });
    }
    checkWake_.notify_all();
}

void UserAmps::runChecks() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(checkMutex_);
            checkWake_.wait(lock, [this] { return checkQuit_ || !checks_.empty(); });
            if (checkQuit_) return;
            job = std::move(checks_.front());
            checks_.pop_front();
        }
        try {
            job();
        } catch (...) {
        }
    }
}

sas::AmpRecipe UserAmps::defaultRecipe() {
    const sas::BlockCatalogue& cat = sas::embeddedBlocks();
    sas::AmpRecipe r;
    r.id = sas::newAmpId();
    r.name = "New amp";
    r.colour = "#8a2b2b";
    const std::array<std::array<const char*, 3>, 6> blocks{{{"I1", "input", "high"},
                                                            {"G1", "gain", "normal"},
                                                            {"S1", "stack", "marshall"},
                                                            {"M1", "master", "volume"},
                                                            {"PI1", "pi", "longtail"},
                                                            {"P1", "power", "el34x4"}}};
    for (const auto& [instance, kind, variant] : blocks) {
        const sas::BlockVariantDef* v = cat.find(kind, variant, 0);
        r.blocks.push_back({instance, kind, variant, v ? v->version : 1});
    }
    r.nextInstance = 2;
    return r;
}

sas::AmpDef UserAmps::emptySlotDef(int slot) {
    sas::AmpDef def = emptyBase();
    def.id = "user_slot_" + std::to_string(slot + 1);
    def.name = "User amp " + std::to_string(slot + 1);
    return def;
}

void UserAmps::set(int slot, const sas::AmpRecipe& recipe, sas::ValidationMode mode) {
    if (!validSlot(slot)) return;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        Slot& s = slots_[std::size_t(slot)];
        ++s.generation;
        s.recipe = recipe;
        s.job = recipe;
        s.jobMode = mode;
        s.done.reset();
        s.unreadable.clear();
        s.status = {UserAmpStatus::State::Building, {}};
    }
    wake_.notify_all();
}

void UserAmps::clear(int slot) {
    if (!validSlot(slot)) return;
    const std::lock_guard<std::mutex> lock(mutex_);
    Slot& s = slots_[std::size_t(slot)];
    ++s.generation;
    s.recipe.reset();
    s.job.reset();
    s.done.reset();
    s.drawings.reset();
    s.passing.reset();
    s.unreadable.clear();
    s.status = {};
}

std::optional<UserAmps::Passing> UserAmps::passing(int slot) const {
    if (!validSlot(slot)) return std::nullopt;
    const std::lock_guard<std::mutex> lock(mutex_);
    return slots_[std::size_t(slot)].passing;
}

sas::AmpDef UserAmps::buildPassed(const Passing& passing) {
    const sas::AmpBuildResult built = sas::buildAmp(passing.recipe, sas::embeddedBlocks());
    if (!built.ok) throw std::runtime_error(built.error);
    sas::AmpDef def = sas::loadBuiltAmp(built);
    if (def.probes.size() != passing.probeFullScales.size()) throw std::runtime_error("the amp's meters are not the ones it was validated with");
    def.outputDb = passing.outputDb;
    for (std::size_t i = 0; i < def.probes.size(); ++i) def.probes[i].fullScale = passing.probeFullScales[i];
    return def;
}

void UserAmps::restore(int slot, const std::optional<Passing>& passing, const std::optional<sas::AmpRecipe>& newest) {
    if (!validSlot(slot)) return;
    std::optional<sas::AmpDrawings> drawings;
    if (passing) {
        try {
            drawings = sas::buildDrawings(passing->recipe, sas::embeddedBlocks());
        } catch (const std::exception&) {
            // no drawings of its own: the Circuit page gets the default amp's
        }
    }
    const bool rebuild = newest && (!passing || sas::recipeToJson(*newest) != sas::recipeToJson(passing->recipe));
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        Slot& s = slots_[std::size_t(slot)];
        ++s.generation;
        s.done.reset();
        s.unreadable.clear();
        s.passing = passing;
        s.drawings = std::move(drawings);
        s.job.reset();
        if (rebuild) {
            s.recipe = newest;
            s.job = newest;
            s.jobMode = sas::ValidationMode::Reduced;  // the newest recipe is one being worked on
            s.status = {UserAmpStatus::State::Building, {}};
        } else if (passing) {
            s.recipe = passing->recipe;
            s.status = {UserAmpStatus::State::Ready, {}};
        } else {
            s.recipe.reset();
            s.status = {};
        }
    }
    if (rebuild) wake_.notify_all();
}

void UserAmps::keepUnreadable(int slot, const std::string& reason, const std::string& savedText) {
    if (!validSlot(slot)) return;
    const std::lock_guard<std::mutex> lock(mutex_);
    Slot& s = slots_[std::size_t(slot)];
    ++s.generation;
    s.recipe.reset();
    s.job.reset();
    s.done.reset();
    s.drawings.reset();
    s.passing.reset();
    s.unreadable = savedText;
    s.status = {UserAmpStatus::State::Failed, {reason}};
}

std::string UserAmps::unreadableText(int slot) const {
    if (!validSlot(slot)) return {};
    const std::lock_guard<std::mutex> lock(mutex_);
    return slots_[std::size_t(slot)].unreadable;
}

bool UserAmps::current(int slot, std::uint64_t generation) const {
    if (!validSlot(slot)) return false;
    const std::lock_guard<std::mutex> lock(mutex_);
    return slots_[std::size_t(slot)].generation == generation;
}

std::optional<sas::AmpRecipe> UserAmps::recipe(int slot) const {
    if (!validSlot(slot)) return std::nullopt;
    const std::lock_guard<std::mutex> lock(mutex_);
    return slots_[std::size_t(slot)].recipe;
}

UserAmpStatus UserAmps::status(int slot) const {
    if (!validSlot(slot)) return {};
    const std::lock_guard<std::mutex> lock(mutex_);
    return slots_[std::size_t(slot)].status;
}

sas::AmpDrawings UserAmps::drawings(int slot) const {
    if (validSlot(slot)) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (const auto& d = slots_[std::size_t(slot)].drawings) return *d;
    }
    return emptyDrawings();
}

std::vector<UserAmps::Passed> UserAmps::takeFinished() {
    std::vector<Passed> passed;
    const std::lock_guard<std::mutex> lock(mutex_);
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[std::size_t(i)];
        if (!s.done) continue;
        Result r = std::move(*s.done);
        s.done.reset();
        if (r.ok) {
            s.status = {UserAmpStatus::State::Ready, {}};
            s.drawings = std::move(r.drawings);
            Passing p{r.recipe, r.def.outputDb, {}};
            for (const auto& probe : r.def.probes) p.probeFullScales.push_back(probe.fullScale);
            s.passing = std::move(p);
            passed.push_back({i, s.generation, std::move(r.def), r.recipe.partFactors});
        } else {
            s.status = {UserAmpStatus::State::Failed, std::move(r.reasons)};
        }
    }
    return passed;
}

void UserAmps::run() {
    for (;;) {
        int slot = -1;
        std::uint64_t generation = 0;
        sas::AmpRecipe recipe;
        sas::ValidationMode mode = sas::ValidationMode::Reduced;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] {
                if (quit_) return true;
                for (const auto& s : slots_)
                    if (s.job) return true;
                return false;
            });
            if (quit_) return;
            for (int i = 0; i < kSlots && slot < 0; ++i)
                if (slots_[std::size_t(i)].job) slot = i;
            Slot& s = slots_[std::size_t(slot)];
            recipe = std::move(*s.job);
            mode = s.jobMode;
            s.job.reset();
            generation = s.generation;
        }
        const auto stale = [&] {
            const std::lock_guard<std::mutex> lock(mutex_);
            return quit_ || slots_[std::size_t(slot)].generation != generation;
        };
        std::optional<Result> result = buildAndValidate(recipe, mode, stale);
        bool landed = false;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (quit_) return;
            Slot& s = slots_[std::size_t(slot)];
            if (result && s.generation == generation) {
                s.done = std::move(result);
                landed = true;
            }
        }
        if (landed && onFinished_) onFinished_();
    }
}

UserAmpStatus UserAmps::validateFull(int slot) const {
    const auto r = recipe(slot);
    if (!r) return {};
    return validateRecipeFull(*r);
}

UserAmpStatus UserAmps::validateRecipeFull(const sas::AmpRecipe& recipe, const std::function<bool()>& stop) {
    const auto result = buildAndValidate(recipe, sas::ValidationMode::Full, stop ? stop : std::function<bool()>([] { return false; }));
    if (!result) return {UserAmpStatus::State::Failed, {"the check was stopped"}};
    if (!result || !result->ok) return {UserAmpStatus::State::Failed, result ? result->reasons : std::vector<std::string>{}};
    return {UserAmpStatus::State::Ready, {}};
}

std::optional<UserAmps::Result> UserAmps::buildAndValidate(const sas::AmpRecipe& recipe, sas::ValidationMode mode, const std::function<bool()>& stale) {
    Result r;
    r.recipe = recipe;
    try {
        const sas::AmpBuildResult built = sas::buildAmp(recipe, sas::embeddedBlocks());
        if (!built.ok) {
            r.reasons = {built.error};
            return r;
        }
        sas::AmpDef def = sas::loadBuiltAmp(built);
        if (stale()) return std::nullopt;  // validation is the long part: skip it for a recipe nobody wants any more
        // The amp is checked as it will play: with the recipe's component edits (the chain applies them as it does a factory amp's).
        sas::Condition edits;
        edits.parts = recipe.partFactors;
        // `stale` also stops the validation itself (a newer recipe for the slot, or the teardown): its result would be thrown away.
        const sas::ValidationResult v = sas::validateAmp(sas::applyCondition(def, edits), kGainKnobs, mode, stale);
        if (v.stopped) return std::nullopt;
        if (!v.ok) {
            r.reasons = v.reasons;
            return r;
        }
        sas::applyValidation(def, v);
        r.drawings = sas::buildDrawings(recipe, sas::embeddedBlocks());
        r.def = std::move(def);
        r.ok = true;
    } catch (const std::exception& e) {
        r.ok = false;
        r.reasons = {e.what()};
    } catch (...) {  // nothing may leave the service's thread (it would end the host)
        r.ok = false;
        r.reasons = {"the amp could not be built: an unknown error"};
    }
    return r;
}
