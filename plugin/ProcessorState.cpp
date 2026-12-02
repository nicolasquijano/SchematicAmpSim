#include "ProcessorCommon.h"

#include "sas/amp_library.h"

// ------------------------------------------------------------------ state

// Slot A keeps the property names of the first versions ("irData" / "irName"), so older projects still load.
// The NAM pedal of the first instance keeps the property names of the first versions; the others add their number.
static juce::String namPedalKey(const char* base, int instance) { return instance == 0 ? juce::String(base) : juce::String(base) + juce::String(instance + 1); }

// The first cabinet keeps the property names of the first versions; the second one adds "C2".
static juce::String irDataKey(int cabinet, int slot) { return juce::String(slot == 0 ? "irData" : "irDataB") + (cabinet == 0 ? "" : "C2"); }
static juce::String irNameKey(int cabinet, int slot) { return juce::String(slot == 0 ? "irName" : "irNameB") + (cabinet == 0 ? "" : "C2"); }

void SasProcessor::getStateInformation(juce::MemoryBlock& dest) {
    auto state = apvts.copyState();
    {
        const juce::ScopedLock lock(irLock_);
        for (int cabinet = 0; cabinet < 2; ++cabinet)
            for (int s = 0; s < kIrSlots; ++s) {
                const auto& cb = cabs_[cabinet];
            state.removeProperty(irDataKey(cabinet, s), nullptr);
            state.removeProperty(irNameKey(cabinet, s), nullptr);
            if (cb.ir[s].bytes.getSize() > 0 && cb.ir[s].bytes.getSize() <= kMaxStoredIrBytes) {
                state.setProperty(irNameKey(cabinet, s), cb.ir[s].name, nullptr);
                state.setProperty(irDataKey(cabinet, s), juce::Base64::toBase64(cb.ir[s].bytes.getData(), cb.ir[s].bytes.getSize()), nullptr);
            }
        }
    }
    {
        const juce::ScopedLock lock(irLock_);
        for (int k = 0; k < kMultiSlots; ++k) {
            const juce::String dataKey = "mcData" + juce::String(k), nameKey = "mcName" + juce::String(k);
            state.removeProperty(dataKey, nullptr);
            state.removeProperty(nameKey, nullptr);
            if (multi_[k].bytes.getSize() > 0 && multi_[k].bytes.getSize() <= kMaxStoredIrBytes) {
                state.setProperty(nameKey, multi_[k].name, nullptr);
                state.setProperty(dataKey, juce::Base64::toBase64(multi_[k].bytes.getData(), multi_[k].bytes.getSize()), nullptr);
            }
        }
    }
    while (state.getChildWithName("PARTS").isValid()) state.removeChild(state.getChildWithName("PARTS"), nullptr);
    {
        const juce::ScopedLock lock(partsLock_);
        juce::ValueTree node("PARTS");
        for (std::size_t i = 0; i < parts_.size(); ++i) {  // a user slot's edits are in its recipe (USERAMPS)
            if (parts_[i].empty() || isUserAmp(int(i))) continue;
            juce::ValueTree amp("AMP");
            amp.setProperty("id", juce::String(defs_[i].id), nullptr);
            for (const auto& [name, f] : parts_[i]) {
                juce::ValueTree part("PART");
                part.setProperty("n", juce::String(name), nullptr);
                part.setProperty("f", f, nullptr);
                amp.appendChild(part, nullptr);
            }
            node.appendChild(amp, nullptr);
        }
        if (node.getNumChildren() > 0) state.appendChild(node, nullptr);
    }
    // The user slots: the project rebuilds its amps from them, with or without the library file. A SLOT holds the last recipe that passed
    // ("recipe") with what its validation measured ("outputDb", "fullScales"), so it plays again as soon as the project opens, and the newest
    // recipe ("newest") when it is another one (still building, or failed). A slot this build could not read is written back as it came.
    while (state.getChildWithName("USERAMPS").isValid()) state.removeChild(state.getChildWithName("USERAMPS"), nullptr);
    {
        juce::ValueTree node("USERAMPS");
        for (int s = 0; s < kUserSlots; ++s) {
            if (const auto kept = userAmps_->unreadableText(s); !kept.empty()) {
                if (const auto xml = juce::parseXML(juce::String(kept))) node.appendChild(juce::ValueTree::fromXml(*xml), nullptr);
                continue;
            }
            const auto passing = userAmps_->passing(s);
            const auto newest = userRecipe(s);
            if (!passing && !newest) continue;
            juce::ValueTree slot("SLOT");
            slot.setProperty("n", s, nullptr);
            std::string passingJson;
            if (passing) {
                passingJson = sas::recipeToJson(passing->recipe);
                juce::StringArray scales;
                for (double v : passing->probeFullScales) scales.add(juce::String(v, 10));
                slot.setProperty("recipe", juce::String(passingJson), nullptr);
                slot.setProperty("outputDb", juce::String(passing->outputDb, 10), nullptr);
                slot.setProperty("fullScales", scales.joinIntoString(" "), nullptr);
            }
            if (newest) {
                const std::string newestJson = sas::recipeToJson(*newest);
                if (newestJson != passingJson) slot.setProperty("newest", juce::String(newestJson), nullptr);
            }
            node.appendChild(slot, nullptr);
        }
        if (node.getNumChildren() > 0) state.appendChild(node, nullptr);
    }
    while (state.getChildWithName("RACK").isValid()) state.removeChild(state.getChildWithName("RACK"), nullptr);
    state.appendChild(RackState::toTree(rackOrder_), nullptr);
    state.setProperty("rackVersion", RackState::kRackVersion, nullptr);
    state.removeProperty("namData", nullptr);
    state.removeProperty("namName", nullptr);
    state.removeProperty("namCabData", nullptr);
    state.removeProperty("namCabName", nullptr);
    for (int i = 0; i < kNamPedalSlots; ++i) {
        state.removeProperty(namPedalKey("namPedalData", i), nullptr);
        state.removeProperty(namPedalKey("namPedalName", i), nullptr);
    }
    {
        const juce::ScopedLock lock(namLock_);
        for (int i = 0; i < kNamPedalSlots; ++i) {
            const auto& slot = namPedals_[i];
            if (slot.bytes.getSize() > 0 && slot.bytes.getSize() <= kMaxStoredNamBytes) {
                state.setProperty(namPedalKey("namPedalName", i), slot.name, nullptr);
                state.setProperty(namPedalKey("namPedalData", i), juce::Base64::toBase64(slot.bytes.getData(), slot.bytes.getSize()), nullptr);
            }
        }
    }
    {
        const juce::ScopedLock lock(namLock_);
        if (namCabBytes_.getSize() > 0 && namCabBytes_.getSize() <= kMaxStoredNamBytes) {
            state.setProperty("namCabName", namCabName_, nullptr);
            state.setProperty("namCabData", juce::Base64::toBase64(namCabBytes_.getData(), namCabBytes_.getSize()), nullptr);
        }
    }
    {
        const juce::ScopedLock lock(namLock_);
        if (namBytes_.getSize() > 0 && namBytes_.getSize() <= kMaxStoredNamBytes) {
            state.setProperty("namName", namName_, nullptr);
            state.setProperty("namData", juce::Base64::toBase64(namBytes_.getData(), namBytes_.getSize()), nullptr);
        }
    }
    if (auto xml = state.createXml()) copyXmlToBinary(*xml, dest);
}

// A SLOT node (see getStateInformation), read and checked. Its last passing recipe is built here (buildPassed), with the measurements stored
// with it; measurements that are not usable numbers (not finite, or a meter scale that is not positive) are not trusted: that recipe is
// then validated again in the background, as a newest one would be. A slot that cannot be read gets `problem` ("User amp <s+1> ...").
SasProcessor::SlotRead SasProcessor::readUserSlot(const juce::ValueTree& slot, int s) {
    SlotRead out;
    auto read = [&](const char* key) -> std::optional<sas::AmpRecipe> {
        std::string error;
        auto r = sas::recipeFromJson(slot[key].toString().toStdString(), &error);
        if (!r && out.problem.empty()) out.problem = "User amp " + std::to_string(s + 1) + " cannot be read: " + error;
        return r;
    };
    if (slot.hasProperty("recipe")) {
        if (auto r = read("recipe")) {
            // A number as written (a "inf" or "nan" reads as not a number, so it is caught below; JUCE reads the rest whatever the locale).
            const auto number = [](const juce::String& t) {
                return t.containsIgnoreCase("inf") || t.containsIgnoreCase("nan") ? std::numeric_limits<double>::quiet_NaN() : t.getDoubleValue();
            };
            UserAmps::Passing p{std::move(*r), number(slot["outputDb"].toString()), {}};
            bool usable = std::isfinite(p.outputDb);
            for (const auto& v : juce::StringArray::fromTokens(slot["fullScales"].toString(), " ", "")) {
                p.probeFullScales.push_back(number(v));
                usable = usable && std::isfinite(p.probeFullScales.back()) && p.probeFullScales.back() > 0.0;
            }
            if (usable) out.passing = std::move(p);
            else out.newest = std::move(p.recipe);  // validated again (a newest recipe stored with it replaces this below)
        }
    }
    if (slot.hasProperty("newest"))
        if (auto r = read("newest")) out.newest = std::move(r);
    if (out.problem.empty() && !out.passing && !out.newest) out.problem = "User amp " + std::to_string(s + 1) + " holds no recipe";
    if (out.problem.empty() && out.passing) {
        try {
            out.def = UserAmps::buildPassed(*out.passing);
        } catch (const std::exception& e) {
            out.problem = "User amp " + std::to_string(s + 1) + " cannot be built: " + e.what();
        }
    }
    return out;
}

void SasProcessor::putUserSlot(int s, SlotRead read) {
    // The same as what the slot holds: nothing to do (a host may send the same state more than once).
    const auto heldPassing = userAmps_->passing(s);
    const auto heldNewest = userRecipe(s);
    const auto json = [](const std::optional<sas::AmpRecipe>& r) { return r ? sas::recipeToJson(*r) : std::string(); };
    const auto& passing = read.passing;
    const std::string wantedNewest = json(read.newest ? read.newest : (passing ? std::optional(passing->recipe) : std::nullopt));
    if (userAmps_->unreadableText(s).empty() &&
        json(heldPassing ? std::optional(heldPassing->recipe) : std::nullopt) == json(passing ? std::optional(passing->recipe) : std::nullopt) &&
        json(heldNewest) == wantedNewest)
        return;
    userAmps_->restore(s, passing, read.newest);
    installUserAmp(s, read.def ? std::move(*read.def) : UserAmps::emptySlotDef(s),
                   passing ? passing->recipe.partFactors : std::map<std::string, double>{});
}

// Each slot from its SLOT node; a slot that has none (or an older project, which has no USERAMPS node) is emptied: a project is restored as it
// was saved. The last recipe that passed is built here, before setStateInformation returns, and plays at once with the measurements stored
// with it (no validation, no message thread needed: an offline render that starts right away hears it); a different newest recipe is
// validated in the background as setUserRecipe does. A slot the same as the one held is left alone. A slot that cannot be read opens empty
// and Failed, its text kept for the next save.
void SasProcessor::restoreUserAmps(const juce::ValueTree& tree) {
    std::array<juce::ValueTree, kUserSlots> nodes;
    if (const auto node = tree.getChildWithName("USERAMPS"); node.isValid())
        for (const auto slot : node)
            if (const int s = int(slot["n"]); s >= 0 && s < kUserSlots) nodes[std::size_t(s)] = slot;
    for (int s = 0; s < kUserSlots; ++s) {
        const auto& slot = nodes[std::size_t(s)];
        if (!slot.isValid()) {
            clearUserSlot(s);
            continue;
        }
        SlotRead read = readUserSlot(slot, s);
        if (!read.problem.empty()) {
            userAmps_->keepUnreadable(s, read.problem, slot.toXmlString(juce::XmlElement::TextFormat().singleLine()).toStdString());
            installUserAmp(s, UserAmps::emptySlotDef(s), {});
            continue;
        }
        putUserSlot(s, std::move(read));
    }
}

// A preset's user slots: the slots it does not carry are left as they are. Each one it carries goes where My amps would put it (the slot
// holding the same amp id, else the first free slot: no recipe and not unreadable); with none free, or when it cannot be read, it is not
// loaded and `skipped` says so.
std::array<int, UserAmps::kSlots> SasProcessor::placePresetUserAmps(const juce::ValueTree& tree, PresetUserAmps* skipped) {
    std::array<int, kUserSlots> landed;
    landed.fill(-1);
    std::array<bool, kUserSlots> taken{};  // filled by this preset already
    const auto node = tree.getChildWithName("USERAMPS");
    if (!node.isValid()) return landed;
    for (const auto slot : node) {
        const int from = int(slot["n"]);
        if (from < 0 || from >= kUserSlots) continue;
        SlotRead read = readUserSlot(slot, from);
        if (!read.problem.empty()) {
            if (skipped) skipped->unreadable.push_back(read.problem);
            continue;
        }
        const sas::AmpRecipe& recipe = read.newest ? *read.newest : read.passing->recipe;
        int target = -1;
        for (int s = 0; s < kUserSlots && target < 0; ++s) {
            const auto held = userRecipe(s);
            if (!taken[std::size_t(s)] && held && held->id == recipe.id) target = s;
        }
        for (int s = 0; s < kUserSlots && target < 0; ++s)
            if (!taken[std::size_t(s)] && userSlotFree(s)) target = s;
        if (target < 0) {
            if (skipped) skipped->noSlot.push_back(recipe.name);
            continue;
        }
        taken[std::size_t(target)] = true;
        landed[std::size_t(from)] = target;
        putUserSlot(target, std::move(read));
    }
    return landed;
}

// The second amp's gain pots 3 to 5 (clean_gain__2, gain4__2, gain5__2) came after 0.9.0-beta: until then a lane-B amp played those knobs at
// its own circuit default. A project older than them sets each one to that default (the amp's ui knob, 0..1, times 10, as readSettings reads
// it back) so it sounds as it did; when the amp has no such knob, to the parameter's default, whatever the running instance had.
// `saved` is the project as read (replaceState adds the missing parameters to the tree it is given, so that one cannot tell).
void SasProcessor::restoreLaneBGainPots(const juce::XmlElement& saved) {
    const int amp = int(apvts.getRawParameterValue(RackState::paramId(ids::amp, 1))->load() + 0.5f);
    const sas::AmpDef def = ampDef(juce::jlimit(0, int(amps().size()) - 1, amp));
    for (const char* base : {ids::cleanGain, ids::gain4, ids::gain5}) {
        const juce::String id = RackState::paramId(base, 1);
        bool present = false;
        for (const auto* e : saved.getChildWithTagNameIterator("PARAM")) present = present || e->getStringAttribute("id") == id;
        if (present) continue;  // saved by a version that has it
        auto* param = apvts.getParameter(id);
        if (param == nullptr) continue;
        float plain = param->convertFrom0to1(param->getDefaultValue());
        for (const auto& u : def.ui) {
            if (u.param != base) continue;
            if (!u.knob.empty()) plain = float(10.0 * def.preamp.knobs[def.knobIndex(u.knob)].def);
            else if (!u.powerKnob.empty()) plain = float(10.0 * def.power.knobs[def.powerKnobIndex(u.powerKnob)].def);
        }
        param->setValueNotifyingHost(param->convertTo0to1(plain));
    }
}

void SasProcessor::setStateInformation(const void* data, int size) { restoreState(data, size, false, nullptr); }

// A project (the host's setStateInformation) or a preset (loadPreset): the same, but for the user slots (see loadPreset).
void SasProcessor::restoreState(const void* data, int size, bool preset, PresetUserAmps* skipped) {
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, size));
    if (!xml || !xml->hasTagName(apvts.state.getType())) return;
    const auto tree = juce::ValueTree::fromXml(*xml);
    // The amp of each lane before: a lane whose preset amp is a user amp that was not loaded keeps it.
    std::array<float, 2> ampBefore{};
    for (int inst = 0; inst < 2; ++inst)
        if (auto* v = apvts.getRawParameterValue(RackState::paramId(ids::amp, inst))) ampBefore[std::size_t(inst)] = v->load();
    apvts.replaceState(tree);
    restoreParts(tree);
    if (!preset) {
        restoreUserAmps(tree);
    } else {
        const auto landed = placePresetUserAmps(tree, skipped);
        for (int inst = 0; inst < 2; ++inst) {
            auto* param = apvts.getParameter(RackState::paramId(ids::amp, inst));
            if (param == nullptr) continue;
            const int amp = int(param->convertFrom0to1(param->getValue()) + 0.5f);
            if (!isUserAmp(amp)) continue;
            const int from = amp - kUserSlotFirst;
            const int to = landed[std::size_t(from)];
            bool carried = false;
            if (const auto node = tree.getChildWithName("USERAMPS"); node.isValid())
                for (const auto slot : node) carried = carried || int(slot["n"]) == from;
            if (!carried) continue;  // the preset named a slot it does not hold: it stays as the preset says
            const float wanted = to >= 0 ? float(kUserSlotFirst + to) : ampBefore[std::size_t(inst)];
            if (int(wanted + 0.5f) != amp) param->setValueNotifyingHost(param->convertTo0to1(wanted));
        }
    }
    restoreLaneBGainPots(*xml);
    // A state from before the rack has no order: it comes from the old parameters.
    if (const auto rack = tree.getChildWithName("RACK"); rack.isValid()) rackOrder_ = RackState::fromTree(rack);
    else rackOrder_ = RackState::fromLegacy(apvts, tree.hasProperty("namPedalData"));
    syncRack(sas::Transition::Immediate);
    for (int cabinet = 0; cabinet < 2; ++cabinet)
        for (int s = 0; s < kIrSlots; ++s) {
            if (tree.hasProperty(irDataKey(cabinet, s))) {
                juce::MemoryOutputStream out;
                if (juce::Base64::convertFromBase64(out, tree[irDataKey(cabinet, s)].toString()) && out.getDataSize() > 0)
                    if (!loadImpulseResponseFromMemory(out.getData(), out.getDataSize(), tree[irNameKey(cabinet, s)].toString(), s, cabinet)) clearImpulseResponse(s, cabinet);
            } else {
                clearImpulseResponse(s, cabinet);
            }
        }
    for (int k = 0; k < kMultiSlots; ++k) {
        const juce::String dataKey = "mcData" + juce::String(k), nameKey = "mcName" + juce::String(k);
        if (tree.hasProperty(dataKey)) {
            juce::MemoryOutputStream out;
            if (juce::Base64::convertFromBase64(out, tree[dataKey].toString()) && out.getDataSize() > 0)
                if (!loadMultiImpulseFromMemory(out.getData(), out.getDataSize(), tree[nameKey].toString(), k)) clearMultiImpulse(k);
        } else {
            clearMultiImpulse(k);
        }
    }
    if (tree.hasProperty("namData")) {
        juce::MemoryOutputStream out;
        if (juce::Base64::convertFromBase64(out, tree["namData"].toString()) && out.getDataSize() > 0)
            if (!loadNamFromMemory(out.getData(), out.getDataSize(), tree["namName"].toString())) clearNamModel();
    } else {
        clearNamModel();
    }
    for (int i = 0; i < kNamPedalSlots; ++i) {
        if (tree.hasProperty(namPedalKey("namPedalData", i))) {
            juce::MemoryOutputStream out;
            if (juce::Base64::convertFromBase64(out, tree[namPedalKey("namPedalData", i)].toString()) && out.getDataSize() > 0)
                if (!loadNamPedalFromMemory(out.getData(), out.getDataSize(), tree[namPedalKey("namPedalName", i)].toString(), i)) clearNamPedal(i);
        } else {
            clearNamPedal(i);
        }
    }
    if (tree.hasProperty("namCabData")) {
        juce::MemoryOutputStream out;
        if (juce::Base64::convertFromBase64(out, tree["namCabData"].toString()) && out.getDataSize() > 0)
            if (!loadNamCabFromMemory(out.getData(), out.getDataSize(), tree["namCabName"].toString())) clearNamCab();
    } else {
        clearNamCab();
    }
}

void SasProcessor::applyEqPreset(int index, int instance) {
    if (index < 0 || index >= kEqPresetCount) return;
    const EqPreset& p = kEqPresets[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    set(ids::eqOn, 1.0);
    set(ids::eqHpf, p.hpfHz);
    set(ids::eqLpf, p.lpfHz);
    for (int b = 0; b < 5; ++b) {
        set(ids::eqFreq[b], p.band[std::size_t(b)].freq);
        set(ids::eqGain[b], p.band[std::size_t(b)].gainDb);
        set(ids::eqQ[b], p.band[std::size_t(b)].q);
    }
    // The presets are made of five bands; the three added ones are left flat at their own places.
    const sas::EqParams flat;
    for (int b = 5; b < sas::EqParams::kBands; ++b) {
        set(ids::eqFreq[b], flat.band[std::size_t(b)].freq);
        set(ids::eqGain[b], 0.0);
        set(ids::eqQ[b], flat.band[std::size_t(b)].q);
    }
}

void SasProcessor::applyTapePreset(int index, int instance) {
    if (index < 0 || index >= kTapePresetCount) return;
    const TapePreset& p = kTapePresets[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    set(ids::tpOn, p.on ? 1.0 : 0.0);
    if (!p.on) return;  // "Off" only switches it off, so the knobs keep what the player had set
    set(ids::tpTime, p.timeMs);
    set(ids::tpHeads, p.heads);
    set(ids::tpIntensity, p.intensity);
    set(ids::tpMix, p.mix);
    set(ids::tpTone, p.toneHz);
    set(ids::tpWow, p.wow);
    set(ids::tpFlutter, p.flutter);
    set(ids::tpSat, p.saturation);
    set(ids::tpStereo, p.stereo ? 1.0 : 0.0);
}

void SasProcessor::applyFuzzPreset(int index, int instance) {
    if (index < 0 || index >= kFuzzPresetCount) return;
    const FuzzPreset& p = kFuzzPresets[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    set(ids::fzOn, p.on ? 1.0 : 0.0);
    if (!p.on) return;  // "Off" only switches it off, so the knobs keep what the player had set
    set(ids::fzType, p.type);
    set(ids::fzFuzz, p.fuzz);
    set(ids::fzTone, p.tone);
    set(ids::fzBias, p.bias);
    set(ids::fzMix, p.mix);
    set(ids::fzLevel, p.levelDb);
}

// The factory presets of the modules that have no function of their own (plugin/ModulePresets.h): they list the parameters they set.
void SasProcessor::applyModulePreset(sas::ModuleType type, int index, int instance) {
    const PresetList list = modulePresets(type);
    if (index < 0 || index >= list.count) return;
    const ModulePreset& preset = list.items[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    if (const char* on = RackState::onId(type)) {
        set(on, preset.on ? 1.0 : 0.0);
        if (!preset.on) return;  // "Off" only switches it off, so the knobs keep what the player had set
    }
    for (const auto& v : preset.v)
        if (v.id) set(v.id, v.value);
}

void SasProcessor::resetTubes(int instance) {
    if (auto* q = apvts.getParameter(RackState::paramId(ids::tube, instance))) {
        q->beginChangeGesture();
        q->setValueNotifyingHost(q->convertTo0to1(0.0f));  // 0 = the amp's own
        q->endChangeGesture();
    }
}

// A factory preset of the amp that instance `instance` has selected (amp.json "presets"): its knobs, its channel and its switches.
void SasProcessor::applyAmpPreset(int index, int instance) {
    const auto& def = defs_[std::size_t(selectedAmpIndex(instance))];
    if (index < 0 || index >= int(def.presets.size())) return;
    const sas::AmpPresetDef& preset = def.presets[std::size_t(index)];
    auto set = [this, instance](const juce::String& base, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(base.toRawUTF8(), instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    for (const auto& [param, value] : preset.params) set(param, value);
    if (!preset.jack.empty()) set(ids::jack, double(def.jackIndex(preset.jack)));
    for (const auto& [name, position] : preset.selectors)
        for (std::size_t i = 0; i < def.preamp.selectors.size() && i < 6; ++i)
            if (def.preamp.selectors[i].name == name) set(ids::sel[i], double(position));
}

namespace {
// The parameters a user preset of an amp keeps: the amp's own knobs, the jack and the selectors, and the condition.
std::vector<juce::String> userPresetParams(const sas::AmpDef& def) {
    std::vector<juce::String> v;
    for (const auto& u : def.ui) v.push_back(juce::String(u.param));
    v.push_back(ids::jack);
    for (const char* s : ids::sel) v.push_back(s);
    for (const char* s : {ids::bias, ids::sag, ids::tube, ids::wear, ids::unit}) v.push_back(s);
    return v;
}
}  // namespace

juce::File SasProcessor::ampPresetFolder(const std::string& ampId) {
    return presetFolder().getChildFile("Amps").getChildFile(juce::File::createLegalFileName(juce::String(ampId)));
}

juce::StringArray SasProcessor::userAmpPresets(int instance) const {
    juce::StringArray names;
    for (const auto& f : ampPresetFolder(defs_[std::size_t(selectedAmpIndex(instance))].id).findChildFiles(juce::File::findFiles, false, "*.sasamp"))
        names.add(f.getFileNameWithoutExtension());
    names.sort(true);
    return names;
}

bool SasProcessor::saveUserAmpPreset(const juce::String& name, int instance) {
    const int amp = selectedAmpIndex(instance);
    const auto& def = defs_[std::size_t(amp)];
    const auto legal = juce::File::createLegalFileName(name.trim());
    if (legal.isEmpty()) return false;
    juce::XmlElement xml("AmpPreset");
    xml.setAttribute("amp", juce::String(def.id));
    for (const auto& base : userPresetParams(def))
        if (auto* q = apvts.getParameter(RackState::paramId(base.toRawUTF8(), instance))) {
            auto* e = xml.createNewChildElement("P");
            e->setAttribute("id", base);
            e->setAttribute("v", double(q->convertFrom0to1(q->getValue())));
        }
    for (const auto& [part, f] : partFactors(amp)) {
        auto* e = xml.createNewChildElement("PART");
        e->setAttribute("n", juce::String(part));
        e->setAttribute("f", f);
    }
    const auto file = ampPresetFolder(def.id).getChildFile(legal + ".sasamp");
    file.getParentDirectory().createDirectory();
    return file.replaceWithText(xml.toString());
}

bool SasProcessor::applyUserAmpPreset(const juce::String& name, int instance) {
    const int amp = selectedAmpIndex(instance);
    const auto& def = defs_[std::size_t(amp)];
    const std::unique_ptr<juce::XmlElement> xml(juce::XmlDocument::parse(ampPresetFolder(def.id).getChildFile(juce::File::createLegalFileName(name) + ".sasamp")));
    if (!xml || !xml->hasTagName("AmpPreset") || xml->getStringAttribute("amp") != juce::String(def.id)) return false;
    std::map<std::string, double> parts;
    for (const auto* e : xml->getChildIterator()) {
        if (e->hasTagName("P")) {
            if (auto* q = apvts.getParameter(RackState::paramId(e->getStringAttribute("id").toRawUTF8(), instance))) {
                q->beginChangeGesture();
                q->setValueNotifyingHost(q->convertTo0to1(float(e->getDoubleAttribute("v"))));
                q->endChangeGesture();
            }
        } else if (e->hasTagName("PART")) {
            parts[e->getStringAttribute("n").toStdString()] = e->getDoubleAttribute("f", 1.0);
        }
    }
    setPartFactors(amp, parts);  // a preset without edits clears the ones that were there
    return true;
}

bool SasProcessor::deleteUserAmpPreset(const juce::String& name, int instance) {
    return ampPresetFolder(defs_[std::size_t(selectedAmpIndex(instance))].id).getChildFile(juce::File::createLegalFileName(name) + ".sasamp").deleteFile();
}

void SasProcessor::applyDefaultAmpPreset(int instance) {
    const auto& def = defs_[std::size_t(selectedAmpIndex(instance))];
    const char* wanted = def.category == "clean" ? "Clean" : def.category == "crunch" ? "Crunch" : def.category == "highgain" ? "Lead" : nullptr;
    if (wanted == nullptr) return;
    for (std::size_t i = 0; i < def.presets.size(); ++i)
        if (def.presets[i].name == wanted) {
            applyAmpPreset(int(i), instance);
            return;
        }
}

void SasProcessor::applyWahPreset(int index, int instance) {
    if (index < 0 || index >= kWahPresetCount) return;
    const WahPreset& p = kWahPresets[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    set(ids::wahOn, p.on ? 1.0 : 0.0);
    if (!p.on) return;  // "Off" only switches it off, so the knobs keep what the player had set
    set(ids::wahMode, p.mode);
    set(ids::wahFilter, p.filter);
    set(ids::wahPos, p.position);
    set(ids::wahHeel, p.heelHz);
    set(ids::wahToe, p.toeHz);
    set(ids::wahQ, p.q);
    set(ids::wahMix, p.mix);
    set(ids::wahLevel, p.levelDb);
    set(ids::wahSens, p.sensitivity);
    set(ids::wahAttack, p.attackMs);
    set(ids::wahRelease, p.releaseMs);
    set(ids::wahDir, p.down ? 1.0 : 0.0);
    set(ids::wahRate, p.rateHz);
    set(ids::wahStereo, p.stereo ? 1.0 : 0.0);
}

void SasProcessor::applyDelayPreset(int index, int instance) {
    if (index < 0 || index >= kDelayPresetCount) return;
    const DelayPreset& p = kDelayPresets[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    set(ids::dlyOn, p.on ? 1.0 : 0.0);
    if (!p.on) return;  // "Off" only switches it off, so the knobs keep what the player had set
    set(ids::dlySync, 0.0);
    set(ids::dlyTime, p.timeMs);
    set(ids::dlyFeedback, p.feedback);
    set(ids::dlyMix, p.mix);
    set(ids::dlyTone, p.toneHz);
    set(ids::dlyPing, p.pingPong ? 1.0 : 0.0);
    set(ids::dlyAnalog, p.analog ? 1.0 : 0.0);
}

void SasProcessor::applyReverbPreset(int index, int instance) {
    if (index < 0 || index >= kReverbPresetCount) return;
    const ReverbPreset& p = kReverbPresets[index];
    auto set = [this, instance](const char* id, double value) {
        if (auto* q = apvts.getParameter(RackState::paramId(id, instance))) {
            q->beginChangeGesture();
            q->setValueNotifyingHost(q->convertTo0to1(float(value)));
            q->endChangeGesture();
        }
    };
    set(ids::plOn, p.on ? 1.0 : 0.0);
    if (!p.on) return;
    set(ids::plHall, p.hall ? 1.0 : 0.0);
    set(ids::plDecay, p.decaySec);
    set(ids::plPre, p.preMs);
    set(ids::plTone, p.toneHz);
    set(ids::plLow, p.lowCutHz);
    set(ids::plMix, p.mix);
    set(ids::plMod, p.mod);
    set(ids::plShimmer, p.shimmer);
    set(ids::plShimmerInt, p.shimmerFifth ? 1.0 : 0.0);
}

juce::File SasProcessor::presetFolder() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Schematic Amp Sim").getChildFile("Presets");
}

bool SasProcessor::savePreset(const juce::File& file) {
    juce::MemoryBlock state;
    getStateInformation(state);
    const std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(state.getData(), int(state.getSize())));
    if (!xml) return false;
    file.getParentDirectory().createDirectory();
    return file.replaceWithText(xml->toString());
}

bool SasProcessor::loadPreset(const juce::File& file, PresetUserAmps* skipped) {
    const std::unique_ptr<juce::XmlElement> xml(juce::XmlDocument::parse(file));
    if (!xml || !xml->hasTagName(apvts.state.getType())) return false;
    juce::MemoryBlock state;
    copyXmlToBinary(*xml, state);
    restoreState(state.getData(), int(state.getSize()), true, skipped);
    return true;
}

