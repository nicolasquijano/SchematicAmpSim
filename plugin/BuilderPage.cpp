#include "BuilderPage.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "I18n.h"
#include "PluginEditor.h"
#include "UserAmpLibraryUi.h"
#include "UserAmps.h"
#include "sas/amp_blocks.h"
#include "sas/amp_library.h"

#include <mutex>

namespace {

const char* const kChecking = "Checking for the library\xe2\x80\xa6";

constexpr int kMaxGainStages = 5;  // builtGainSlots(): the builder refuses a sixth gain stage, fixed or not
const juce::Colour kReady{0xff7fc06a};
const juce::Colour kRefused{0xffe0584a};

// The theme's accent comes from the amp's colour, which may be dark (a navy amp): text in it is brightened until it reads on the dark page.
juce::Colour readable(juce::Colour c) {
    for (int i = 0; i < 8 && c.getPerceivedBrightness() < 0.6f; ++i) c = c.brighter(0.3f);
    return c;
}

bool sameRecipe(const std::optional<sas::AmpRecipe>& a, const std::optional<sas::AmpRecipe>& b) {
    if (a.has_value() != b.has_value()) return false;
    if (!a) return true;
    if (a->id != b->id || a->name != b->name || a->colour != b->colour || a->nextInstance != b->nextInstance || a->partFactors != b->partFactors ||
        a->blocks.size() != b->blocks.size())
        return false;
    for (std::size_t i = 0; i < a->blocks.size(); ++i) {
        const auto &x = a->blocks[i], &y = b->blocks[i];
        if (x.instance != y.instance || x.kind != y.kind || x.variant != y.variant || x.version != y.version || x.fixedGain != y.fixedGain) return false;
    }
    return true;
}

// The names of every component a built amp's netlists hold (the second word of a part line: "R G1_RK G1_k 0 2.7k" -> G1_RK, the tubes'
// "T G1_V ..." -> G1_V): what a component edit ("G1_RK", "T:G1_V") can apply to.
std::set<std::string> componentNames(const sas::AmpBuildResult& built) {
    std::set<std::string> names;
    for (const auto& [file, text] : built.files) {
        juce::StringArray lines;
        lines.addLines(juce::String(text));
        for (const auto& line : lines) {
            const auto t = line.trim();
            if (t.isEmpty() || t.startsWithChar('*') || t.startsWithChar('.')) continue;
            juce::StringArray words;
            words.addTokens(t, " \t", "");
            words.removeEmptyStrings();
            if (words.size() >= 2) names.insert(words[1].toStdString());
        }
    }
    return names;
}

void styleCaption(juce::Label& l) {
    l.setFont(AmpLookAndFeel::font(10.5f, true, 0.12f));
    l.setJustificationType(juce::Justification::centredLeft);
    l.setMinimumHorizontalScale(0.7f);
}

}  // namespace

// A block of the recipe: its kind on top in the accent colour, its variant under it; a fixed gain stage has a small resistor in its corner.
class BuilderPage::Card final : public juce::Component {
public:
    Card(const AmpLookAndFeel& look, juce::String title, juce::String variant, bool fixed)
        : look_(look), title_(std::move(title)), variant_(std::move(variant)), fixed_(fixed) {
        setTitle(title_ + ": " + variant_ + (fixed_ ? " (" + tr("Fixed") + ")" : juce::String()));
        setRepaintsOnMouseActivity(true);
    }
    bool fixed() const { return fixed_; }
    void setSelected(bool s) {
        if (selected_ != s) {
            selected_ = s;
            repaint();
        }
    }
    void paint(juce::Graphics& g) override {
        const auto b = getLocalBounds().toFloat().reduced(1.5f);
        g.setColour(look_.background().darker(0.15f).brighter(isMouseOver() ? 0.06f : 0.0f));
        g.fillRoundedRectangle(b, 7.0f);
        if (selected_) {
            g.setColour(readable(look_.accent()).withAlpha(0.3f));
            g.drawRoundedRectangle(b.expanded(0.5f), 7.0f, 3.0f);
        }
        g.setColour(selected_ ? readable(look_.accent()) : look_.panelEdge().brighter(0.2f));
        g.drawRoundedRectangle(b, 7.0f, selected_ ? 1.6f : 1.0f);
        if (fixed_) {  // a resistor where a knob would be: leads, a body, three bands
            const float x = b.getRight() - 25.0f, y = b.getY() + 9.0f;
            g.setColour(look_.label().withAlpha(0.8f));
            g.drawLine(x, y, x + 4.0f, y, 1.2f);
            g.drawLine(x + 16.0f, y, x + 20.0f, y, 1.2f);
            g.drawRoundedRectangle(x + 4.0f, y - 3.0f, 12.0f, 6.0f, 1.5f, 1.1f);
            for (float bx : {7.5f, 10.0f, 12.5f}) g.drawLine(x + bx, y - 2.5f, x + bx, y + 2.5f, 1.0f);
        }
        auto r = getLocalBounds().reduced(6, 5);
        g.setColour(readable(look_.accent()));
        g.setFont(AmpLookAndFeel::font(12.0f, true));
        g.drawFittedText(title_, r.removeFromTop(17), juce::Justification::centred, 1, 0.75f);
        g.setColour(look_.text().withAlpha(0.85f));
        g.setFont(AmpLookAndFeel::font(11.0f));
        g.drawFittedText(variant_, r, juce::Justification::centred, 2, 0.8f);
    }
    void mouseUp(const juce::MouseEvent& e) override {
        if (onClick && e.mouseWasClicked()) onClick();
    }
    std::function<void()> onClick;

private:
    const AmpLookAndFeel& look_;
    juce::String title_, variant_;
    bool fixed_ = false;
    bool selected_ = false;
};

// One of the colours an amp can have: a dot, ringed when it is the amp's.
class BuilderPage::Swatch final : public juce::Component {
public:
    Swatch(const AmpLookAndFeel& look, juce::Colour c) : look_(look), colour_(c) { setRepaintsOnMouseActivity(true); }
    void setChosen(bool on) {
        if (on != chosen_) {
            chosen_ = on;
            repaint();
        }
    }
    void paint(juce::Graphics& g) override {
        const auto b = getLocalBounds().toFloat().reduced(2.0f);
        g.setColour(colour_);
        g.fillEllipse(b.reduced(3.0f));
        if (chosen_ || isMouseOver()) {
            g.setColour(chosen_ ? look_.text() : look_.label().withAlpha(0.6f));
            g.drawEllipse(b.reduced(0.5f), chosen_ ? 2.0f : 1.0f);
        }
    }
    void mouseUp(const juce::MouseEvent& e) override {
        if (onClick && e.mouseWasClicked()) onClick();
    }
    std::function<void()> onClick;

private:
    const AmpLookAndFeel& look_;
    juce::Colour colour_;
    bool chosen_ = false;
};

const juce::StringArray& BuilderPage::colours() {
    static const juce::StringArray c{"#8a2b2b", "#b5651d", "#c9a227", "#4f7a43", "#2f6f73", "#305080", "#5b3f8c", "#3a3a40"};
    return c;
}

juce::StringArray BuilderPage::strings() {
    juce::StringArray s{"Builder", "Input", "Stage {n}", "Follower", "Tone stack", "Master section", "Phase inverter", "Power amp", "VARIANT", "NAME", "COLOUR",
                        "My amp", "New amp", "Remove stage", "Remove follower", "Add a gain stage here", "Add a cathode follower before the tone stack",
                        juce::String::fromUTF8("Building\xe2\x80\xa6"), "Ready: stable, level matched", "Refused:", "Not built:",
                        "Every change is built and checked; the amp plays the last version that passed.", "Save to My amps", "Update from library",
                        "Click a block to choose its variant.",
                        "Select a user amp in lane A to build it, or start a new one.", "All user amp slots are in use.",
                        juce::String::fromUTF8(kChecking),
                        "The amp is checked on the full grid of knob settings before it goes to My amps; it keeps playing meanwhile.",
                        "Checks the amp on the full grid of knob settings, then saves it to My amps.", "Saved to My amps", "Not saved:", "Not saved.",
                        "Updated from My amps", "This amp is not in My amps.",
                        "Replace this amp with its version in My amps (the changes made here are lost).",
                        "There is already an amp named {name} in My amps.", "Replace it with this one, or save this one as a new amp?", "Replace",
                        "Save as new", "Cancel", "Update",
                        "The version in My amps replaces this amp in the project: the changes made here are lost.", "Remove from project",
                        "Empties this user slot: the amp and its changes leave the project. My amps is not changed.",
                        "Remove this amp from the project? Its changes here are lost; My amps is not changed.", "Remove", "Gain knob", "Knob",
                        "Fixed", "The stage's gain is a knob of the amp.",
                        "The stage's gain is fixed: two resistors where the knob's default is (one knob less)."};
    s.addArray(UserAmpLibraryUi::strings());  // the editor's My amps rows
    for (const char* kind : {"input", "gain", "follower", "stack", "master", "pi"})  // the power sections' labels are tube counts and names
        for (const auto* v : sas::embeddedBlocks().variants(kind)) s.addIfNotAlreadyThere(juce::String(v->label));
    return s;
}

BuilderPage::BuilderPage(SasProcessor& processor, const AmpLookAndFeel& look) : processor_(processor), look_(look) {
    nameCaption_.setText(tr("NAME"), juce::dontSendNotification);
    colourCaption_.setText(tr("COLOUR"), juce::dontSendNotification);
    for (auto* l : {&nameCaption_, &colourCaption_, &panelCaption_}) {
        styleCaption(*l);
        addChildComponent(*l);
    }
    status_.setFont(AmpLookAndFeel::font(12.5f, true));
    status_.setMinimumHorizontalScale(1.0f);  // two lines at most, then "...": the full reasons are in the tip
    status_.setJustificationType(juce::Justification::centredLeft);
    addChildComponent(status_);
    emptyNote_.setText(tr("Select a user amp in lane A to build it, or start a new one."), juce::dontSendNotification);
    emptyNote_.setFont(AmpLookAndFeel::font(13.0f));
    emptyNote_.setJustificationType(juce::Justification::centred);
    addChildComponent(emptyNote_);

    name_.setFont(AmpLookAndFeel::font(13.0f));
    name_.setInputRestrictions(60);
    name_.setSelectAllWhenFocused(true);
    name_.onReturnKey = [this] {
        setName(name_.getText());
        unfocusAllComponents();
    };
    name_.onFocusLost = [this] { setName(name_.getText()); };
    name_.onEscapeKey = [this] {
        if (recipe_) name_.setText(juce::String::fromUTF8(recipe_->name.c_str()), juce::dontSendNotification);
        unfocusAllComponents();
    };
    addChildComponent(name_);

    for (int i = 0; i < colours().size(); ++i) {
        auto sw = std::make_unique<Swatch>(look_, juce::Colour::fromString("ff" + colours()[i].substring(1)));
        sw->onClick = [this, i] { clickColour(i); };
        addChildComponent(*sw);
        swatches_.push_back(std::move(sw));
    }

    // The buttons whose action rebuilds the page run it after their click is over (the rebuild deletes the button that was clicked).
    auto later = [this](std::function<void(BuilderPage&)> f) {
        return [safe = juce::Component::SafePointer<BuilderPage>(this), f] {
            juce::MessageManager::callAsync([safe, f] {
                if (safe) f(*safe);
            });
        };
    };
    follower_.setButtonText("+ " + tr("Follower"));
    follower_.setTooltip(tr("Add a cathode follower before the tone stack"));
    follower_.onClick = later([](BuilderPage& p) { p.clickFollower(); });
    remove_.onClick = later([](BuilderPage& p) { p.clickRemove(p.selected_); });
    save_.setButtonText(tr("Save to My amps"));
    update_.setButtonText(tr("Update from library"));
    save_.onClick = [this] { clickSave(); };      // neither rebuilds the page: the buttons stay
    update_.onClick = [this] { clickUpdate(); };
    save_.setEnabled(false);
    update_.setEnabled(false);
    newAmp_.setButtonText(tr("New amp"));
    newAmp_.onClick = later([](BuilderPage& p) { p.clickNewAmp(); });
    removeFromProject_.setButtonText(tr("Remove from project"));
    removeFromProject_.setTooltip(tr("Empties this user slot: the amp and its changes leave the project. My amps is not changed."));
    removeFromProject_.onClick = [this] { clickRemoveFromProject(); };  // asks first: the page is rebuilt only after the answer
    for (auto* b : {&follower_, &remove_, &save_, &update_, &newAmp_, &removeFromProject_}) addChildComponent(*b);
    // The gain knob toggle: two buttons, the state's one lit. A click rebuilds the cards but not these buttons: it runs at once.
    knobCaption_.setText(tr("Gain knob").toUpperCase(), juce::dontSendNotification);
    styleCaption(knobCaption_);
    addChildComponent(knobCaption_);
    knobOn_.setButtonText(tr("Knob"));
    knobFixed_.setButtonText(tr("Fixed"));
    knobOn_.setTooltip(tr("The stage's gain is a knob of the amp."));
    knobFixed_.setTooltip(tr("The stage's gain is fixed: two resistors where the knob's default is (one knob less)."));
    knobOn_.setConnectedEdges(juce::Button::ConnectedOnRight);
    knobFixed_.setConnectedEdges(juce::Button::ConnectedOnLeft);
    knobOn_.onClick = [this] { clickGainKnob(true); };
    knobFixed_.onClick = [this] { clickGainKnob(false); };
    for (auto* b : {&knobOn_, &knobFixed_}) addChildComponent(*b);
    restyle();
    rebuild();
}

// The Full check of "Save to My amps": the checking thread writes the verdict, the message thread takes it (pollSave).
struct BuilderPage::SaveCheck {
    sas::AmpRecipe recipe;
    int slot = -1;
    std::mutex mutex;
    std::optional<UserAmpStatus> verdict;
};

BuilderPage::~BuilderPage() = default;

void BuilderPage::lookAndFeelChanged() { restyle(); }

void BuilderPage::restyle() {
    for (auto* l : {&nameCaption_, &colourCaption_, &panelCaption_, &emptyNote_, &knobCaption_}) l->setColour(juce::Label::textColourId, look_.label());
    for (auto* b : {&knobOn_, &knobFixed_}) b->setColour(juce::TextButton::textColourOnId, readable(look_.accent()));
    name_.setColour(juce::TextEditor::backgroundColourId, look_.background().darker(0.25f));
    name_.setColour(juce::TextEditor::textColourId, look_.text());
    name_.setColour(juce::TextEditor::outlineColourId, look_.panelEdge());
    name_.setColour(juce::TextEditor::focusedOutlineColourId, look_.accent());
    name_.applyColourToAllText(look_.text());
    for (auto& chip : chips_) chip->setColour(juce::TextButton::textColourOnId, readable(look_.accent()));
    updateStatus();
    repaint();
}

void BuilderPage::setSlot(int slot) {
    if (slot == slot_) return;
    slot_ = slot;
    recipe_.reset();
    selected_ = -1;
    localError_.clear();
    rebuild();
    refresh();
}

void BuilderPage::refresh() {
    std::optional<sas::AmpRecipe> now;
    if (slot_ >= 0) now = processor_.userRecipe(slot_);
    if (!sameRecipe(now, recipe_)) {
        recipe_ = std::move(now);
        if (selected_ >= cardCount()) selected_ = -1;
        rebuild();
    }
    pollSave();
    updateLibraryButtons();
    updateStatus();
    if (!recipe_) updateNewAmp();
    updateRemoveFromProject();
}

void BuilderPage::updateRemoveFromProject() {
    const bool show = slot_ >= 0 && (recipe_.has_value() || processor_.userSlotUnreadable(slot_));
    removeFromProject_.setEnabled(check_ == nullptr);
    if (show == removeFromProject_.isVisible()) return;
    removeFromProject_.setVisible(show);
    resized();
}

void BuilderPage::clickRemoveFromProject() {
    if (slot_ < 0 || check_ != nullptr || processor_.userSlotFree(slot_)) return;
    const int slot = slot_;
    auto go = [safe = juce::Component::SafePointer<BuilderPage>(this), slot](bool yes) {
        if (!safe || !yes || safe->slot_ != slot) return;  // no, or the page moved on while the dialog was open
        safe->doRemoveFromProject();
    };
    if (removeAnswer_) {
        go(*removeAnswer_);
        return;
    }
    auto* w = new juce::AlertWindow(tr("Remove from project"), tr("Remove this amp from the project? Its changes here are lost; My amps is not changed."),
                                    juce::MessageBoxIconType::WarningIcon, this);
    w->addButton(tr("Remove"), 1);
    w->addButton(tr("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([go](int r) { go(r == 1); }), true);
}

void BuilderPage::doRemoveFromProject() {
    processor_.removeUserAmp(slot_);
    recipe_.reset();
    selected_ = -1;
    localError_.clear();
    message_.clear();
    rebuild();
    refresh();
}

void BuilderPage::refreshLibrary() {
    updateLibraryButtons();
}

void BuilderPage::updateLibraryButtons() {
    const bool has = recipe_.has_value() && slot_ >= 0;
    save_.setEnabled(has && check_ == nullptr);
    save_.setTooltip(check_ != nullptr ? tr(juce::String::fromUTF8(kChecking)) : tr("Checks the amp on the full grid of knob settings, then saves it to My amps."));
    const bool inLibrary = has && library_ != nullptr && library_->has(recipe_->id);
    update_.setEnabled(inLibrary && check_ == nullptr);
    removeFromProject_.setEnabled(check_ == nullptr);
    update_.setTooltip(!has ? juce::String()
                            : inLibrary ? tr("Replace this amp with its version in My amps (the changes made here are lost).") : tr("This amp is not in My amps."));
}

void BuilderPage::setMessage(int slot, const juce::String& text, juce::Colour colour, const juce::String& tip) {
    messageSlot_ = slot;
    message_ = text;
    messageColour_ = colour;
    messageTip_ = tip;
    updateStatus();
}

void BuilderPage::clickSave() {
    if (!recipe_ || slot_ < 0 || check_ != nullptr) return;
    if (std::string why; !sas::recipeIsSavable(*recipe_, &why)) {  // it would not read back: it never reaches the library
        setMessage(slot_, tr("Not saved:") + " " + juce::String::fromUTF8(why.c_str()), kRefused);
        return;
    }
    auto c = std::make_shared<SaveCheck>();
    c->recipe = *recipe_;
    c->slot = slot_;
    check_ = c;
    message_.clear();
    // The verdict is written on the checking thread; the message thread takes it at once (an async message) or at the editor's next tick.
    std::function<void()> poke = [safe = juce::Component::SafePointer<BuilderPage>(this)] {
        if (safe) safe->pollSave();
    };
    processor_.checkUserRecipeFull(
        c->recipe,
        [c, poke](UserAmpStatus verdict) {
            {
                const std::lock_guard<std::mutex> lock(c->mutex);
                c->verdict = std::move(verdict);
            }
            juce::MessageManager::callAsync(poke);
        },
        fullCheck_);
    updateLibraryButtons();
    updateStatus();
}

void BuilderPage::pollSave() {
    if (check_ == nullptr) return;
    std::optional<UserAmpStatus> verdict;
    {
        const std::lock_guard<std::mutex> lock(check_->mutex);
        verdict = check_->verdict;
    }
    if (!verdict) return;
    const auto c = check_;
    check_.reset();
    finishSave(c->recipe, c->slot, *verdict);
    updateLibraryButtons();
    updateStatus();
}

void BuilderPage::finishSave(const sas::AmpRecipe& checked, int slot, const UserAmpStatus& verdict) {
    if (verdict.state != UserAmpStatus::State::Ready) {  // an amp goes to the library only when it passes the Full grid
        juce::StringArray all;
        for (const auto& r : verdict.reasons) all.add(juce::String::fromUTF8(r.c_str()));
        setMessage(slot, tr("Not saved:") + " " + all[0], kRefused, all.joinIntoString("\n"));
        return;
    }
    saveToLibrary(checked, slot, std::nullopt);  // the version that was checked, whatever was edited meanwhile
}

void BuilderPage::saveToLibrary(sas::AmpRecipe recipe, int slot, std::optional<NameClash> clash) {
    auto library = UserAmpLibraryUi::library();
    std::string error;
    sas::AmpLibrary::SaveResult result;
    if (clash == NameClash::SaveAsNew) {
        // A new amp: a new id, and a name no amp of the library has ("<name> (2)"), since the library names its files after the amps.
        const std::string oldId = recipe.id;
        recipe.id = sas::newAmpId();
        recipe.name = UserAmpLibraryUi::nameForCopy(library.list(), recipe.name);
        result = library.save(recipe, false, &error);
        if (result == sas::AmpLibrary::SaveResult::Saved) {
            // The project's copy is linked to the new amp from now on: it takes the new id and name (its blocks and edits stay as they are).
            if (auto now = processor_.userRecipe(slot); now && now->id == oldId) {
                now->id = recipe.id;
                now->name = recipe.name;
                processor_.setUserRecipe(slot, *now);
                if (slot == slot_) {
                    recipe_ = *now;
                    rebuild();
                }
            }
        }
    } else {
        result = library.save(recipe, clash == NameClash::Replace, &error);
    }
    switch (result) {
        case sas::AmpLibrary::SaveResult::Saved:
            setMessage(slot, tr("Saved to My amps"), kReady);
            if (onLibraryChanged) onLibraryChanged();
            break;
        case sas::AmpLibrary::SaveResult::NameTaken:
            if (clash) {  // the answer was given already (a copy's name taken meanwhile): no second question
                setMessage(slot, tr("Not saved."), kRefused);
                break;
            }
            askNameClash(recipe.name, [safe = juce::Component::SafePointer<BuilderPage>(this), recipe, slot](NameClash answer) {
                if (!safe) return;
                if (answer == NameClash::Cancel) safe->setMessage(slot, tr("Not saved."), safe->look_.label());
                else safe->saveToLibrary(recipe, slot, answer);
            });
            break;
        case sas::AmpLibrary::SaveResult::WriteFailed:
            setMessage(slot, tr("Not saved:") + " " + juce::String::fromUTF8(error.c_str()), kRefused);
            break;
    }
}

void BuilderPage::askNameClash(const std::string& ampName, std::function<void(NameClash)> answer) {
    if (nameClashAnswer_) {
        answer(*nameClashAnswer_);
        return;
    }
    const juce::String name = juce::String::fromUTF8(ampName.c_str());
    auto* w = new juce::AlertWindow(tr("There is already an amp named {name} in My amps.").replace("{name}", name),
                                    tr("Replace it with this one, or save this one as a new amp?"), juce::MessageBoxIconType::QuestionIcon, this);
    w->addButton(tr("Replace"), 1);
    w->addButton(tr("Save as new"), 2, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton(tr("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([answer](int r) {
                           answer(r == 1 ? NameClash::Replace : r == 2 ? NameClash::SaveAsNew : NameClash::Cancel);
                       }),
                       true);
}

void BuilderPage::clickUpdate() {
    if (!recipe_ || slot_ < 0 || check_ != nullptr || library_ == nullptr || !library_->has(recipe_->id)) return;
    const int slot = slot_;
    const std::string id = recipe_->id;
    auto go = [safe = juce::Component::SafePointer<BuilderPage>(this), slot, id](bool yes) {
        if (!safe || !yes) return;
        if (safe->slot_ != slot || !safe->recipe_ || safe->recipe_->id != id) return;  // the page moved on while the dialog was open
        safe->doUpdate();
    };
    if (updateAnswer_) {
        go(*updateAnswer_);
        return;
    }
    auto* w = new juce::AlertWindow(tr("Update from library"), tr("The version in My amps replaces this amp in the project: the changes made here are lost."),
                                    juce::MessageBoxIconType::WarningIcon, this);
    w->addButton(tr("Update"), 1);
    w->addButton(tr("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([go](int r) { go(r == 1); }), true);
}

void BuilderPage::doUpdate() {
    std::string error;
    const auto stored = UserAmpLibraryUi::library().load(recipe_->id, &error);
    if (!stored) {
        setMessage(slot_, tr("Could not load from My amps:") + " " + juce::String::fromUTF8(error.c_str()), kRefused);
        if (onLibraryChanged) onLibraryChanged();  // the file went bad: the list says why
        return;
    }
    // The project's copy is replaced entirely: blocks, name, colour and edits are the library's (a library amp saved without edits has none).
    if (apply(*stored)) {
        selected_ = -1;
        rebuild();
        setMessage(slot_, tr("Updated from My amps"), look_.label());
    }
}

int BuilderPage::gainCount() const {
    if (!recipe_) return 0;
    return int(std::count_if(recipe_->blocks.begin(), recipe_->blocks.end(), [](const sas::BlockInstance& b) { return b.kind == "gain"; }));
}

juce::String BuilderPage::kindTitle(int i) const {
    const auto& kind = recipe_->blocks[std::size_t(i)].kind;
    if (kind == "gain") {
        int n = 0;
        for (int k = 0; k <= i; ++k) n += recipe_->blocks[std::size_t(k)].kind == "gain" ? 1 : 0;
        return tr("Stage {n}").replace("{n}", juce::String(n));
    }
    if (kind == "input") return tr("Input");
    if (kind == "follower") return tr("Follower");
    if (kind == "stack") return tr("Tone stack");
    if (kind == "master") return tr("Master section");
    if (kind == "pi") return tr("Phase inverter");
    if (kind == "power") return tr("Power amp");
    return juce::String(kind);
}

juce::String BuilderPage::cardKind(int i) const { return recipe_ && i >= 0 && i < cardCount() ? kindTitle(i) : juce::String(); }

juce::String BuilderPage::cardVariant(int i) const {
    if (!recipe_ || i < 0 || i >= cardCount()) return {};
    const auto& b = recipe_->blocks[std::size_t(i)];
    if (const auto* v = sas::embeddedBlocks().find(b.kind, b.variant, b.version)) return tr(juce::String(v->label));
    return juce::String(b.variant);
}

bool BuilderPage::addVisible(int card) const {
    return recipe_ && card >= 0 && card < cardCount() && recipe_->blocks[std::size_t(card)].kind == "gain" && gainCount() < kMaxGainStages;
}

bool BuilderPage::removeVisible(int card) const {
    if (!recipe_ || card < 0 || card >= cardCount()) return false;
    const auto& kind = recipe_->blocks[std::size_t(card)].kind;
    if (kind == "follower") return true;
    if (kind != "gain") return false;
    for (int k = 0; k < card; ++k)
        if (recipe_->blocks[std::size_t(k)].kind == "gain") return true;  // not the first gain stage: an amp keeps at least one
    return false;
}

bool BuilderPage::followerAddVisible() const {
    if (!recipe_) return false;
    bool stack = false;
    for (const auto& b : recipe_->blocks) {
        if (b.kind == "follower") return false;
        stack = stack || b.kind == "stack";
    }
    return stack;
}

bool BuilderPage::apply(const sas::AmpRecipe& next) {
    if (slot_ < 0) return false;
    const auto built = sas::buildAmp(next, sas::embeddedBlocks());
    if (!built.ok) {
        localError_ = juce::String(built.error);
        updateStatus();
        return false;
    }
    localError_.clear();
    message_.clear();
    processor_.setUserRecipe(slot_, next);
    recipe_ = next;
    rebuild();
    updateStatus();
    return true;
}

void BuilderPage::clickCard(int i) {
    if (!recipe_ || i < 0 || i >= cardCount()) return;
    selected_ = i;
    rebuild();
}

void BuilderPage::clickVariant(const juce::String& variantId) {
    if (!recipe_ || selected_ < 0 || selected_ >= cardCount()) return;
    sas::AmpRecipe next = *recipe_;
    const sas::BlockInstance old = next.blocks[std::size_t(selected_)];
    const auto* v = sas::embeddedBlocks().find(old.kind, variantId.toStdString(), 0);
    if (v == nullptr || (old.variant == v->id && old.version == v->version)) return;
    // The rule for the block's component edits: an edit is kept when the new variant has a part of the same name (same instance, same
    // part: the player's value goes on the same component, "G1_RK", or the same tube, "T:G1_V"); the edits of the old variant's parts
    // that are gone are dropped. removeBlock drops all of them with the block, then the block comes back in its place with its new
    // variant and the edits that still apply are put back.
    std::map<std::string, double> own;
    const std::string part = old.instance + "_", tube = "T:" + old.instance + "_";
    for (const auto& [key, factor] : next.partFactors)
        if (key.rfind(part, 0) == 0 || key.rfind(tube, 0) == 0) own[key] = factor;
    sas::removeBlock(next, old.instance);
    sas::BlockInstance swapped = old;
    swapped.variant = v->id;
    swapped.version = v->version;
    next.blocks.insert(next.blocks.begin() + selected_, swapped);
    const auto built = sas::buildAmp(next, sas::embeddedBlocks());
    if (!built.ok) {
        localError_ = juce::String(built.error);
        updateStatus();
        return;
    }
    const auto names = componentNames(built);
    for (const auto& [key, factor] : own)
        if (names.count(key.rfind("T:", 0) == 0 ? key.substr(2) : key) != 0) next.partFactors[key] = factor;
    apply(next);
}

void BuilderPage::clickAdd(int card) {
    if (!recipe_ || card < 0 || card >= cardCount() || recipe_->blocks[std::size_t(card)].kind != "gain") return;
    sas::AmpRecipe next = *recipe_;
    const auto* v = sas::embeddedBlocks().find("gain", "normal", 0);
    if (v == nullptr) return;
    // Fixed, as most stages of a real amp are (one gain knob is the usual): the player can give it a knob with the toggle.
    const sas::BlockInstance added{"G" + std::to_string(next.nextInstance++), "gain", "normal", v->version, true};
    next.blocks.insert(next.blocks.begin() + card + 1, added);
    if (apply(next)) {
        selected_ = card + 1;
        rebuild();
    }
}

bool BuilderPage::cardFixed(int i) const {
    return recipe_ && i >= 0 && i < cardCount() && recipe_->blocks[std::size_t(i)].kind == "gain" && recipe_->blocks[std::size_t(i)].fixedGain;
}

void BuilderPage::clickGainKnob(bool knob) {
    if (!recipe_ || selected_ < 0 || selected_ >= cardCount()) return;
    const auto& b = recipe_->blocks[std::size_t(selected_)];
    if (b.kind != "gain" || b.fixedGain == !knob) return;
    sas::AmpRecipe next = *recipe_;
    next.blocks[std::size_t(selected_)].fixedGain = !knob;
    // The stage's edits of the parts that are gone (the pot's sections, or the fixed resistors) are dropped; the others stay.
    const auto built = sas::buildAmp(next, sas::embeddedBlocks());
    if (!built.ok) {
        localError_ = juce::String(built.error);
        updateStatus();
        return;
    }
    sas::dropVanishedEdits(next, b.instance, built);
    apply(next);
}

void BuilderPage::clickRemove(int card) {
    if (!removeVisible(card)) return;
    sas::AmpRecipe next = *recipe_;
    sas::removeBlock(next, recipe_->blocks[std::size_t(card)].instance);  // with its edits
    if (apply(next)) {
        selected_ = -1;
        rebuild();
    }
}

void BuilderPage::clickFollower() {
    if (!recipe_) return;
    for (int i = 0; i < cardCount(); ++i)
        if (recipe_->blocks[std::size_t(i)].kind == "follower") {
            clickRemove(i);
            return;
        }
    if (!followerAddVisible()) return;
    const auto* v = sas::embeddedBlocks().find("follower", "cf", 0);
    if (v == nullptr) return;
    sas::AmpRecipe next = *recipe_;
    auto at = std::find_if(next.blocks.begin(), next.blocks.end(), [](const sas::BlockInstance& b) { return b.kind == "stack"; });
    const int index = int(at - next.blocks.begin());
    next.blocks.insert(at, {"F" + std::to_string(next.nextInstance++), "follower", "cf", v->version});
    if (apply(next)) {
        selected_ = index;
        rebuild();
    }
}

void BuilderPage::selectSlotInLaneA(int slot) {
    const int amp = processor_.userSlotFirst() + slot;
    if (amp == processor_.selectedAmpIndex()) return;
    if (auto* param = processor_.apvts.getParameter(ids::amp)) {
        param->beginChangeGesture();
        param->setValueNotifyingHost(param->convertTo0to1(float(amp)));
        param->endChangeGesture();
    }
    processor_.resetTubes(0);  // as the amp list does: the new amp comes with its own tubes
}

int BuilderPage::newAmpSlot() const {
    // A slot the project could not read is not empty: it keeps its saved text until the player removes it.
    if (slot_ >= 0 && processor_.userSlotFree(slot_)) return slot_;  // the selected slot is empty: the amp goes there
    for (int s = 0; s < SasProcessor::kUserSlots; ++s)
        if (processor_.userSlotFree(s)) return s;
    return -1;  // every slot holds an amp: a new one would overwrite the player's, so there is none
}

void BuilderPage::updateNewAmp() {
    const bool can = newAmpSlot() >= 0;
    newAmp_.setEnabled(can);
    newAmp_.setTooltip(can ? juce::String() : tr("All user amp slots are in use."));
}

void BuilderPage::clickNewAmp() {
    const int target = newAmpSlot();
    if (target < 0) return;
    sas::AmpRecipe r = UserAmps::defaultRecipe();  // input/high, gain/normal, stack/marshall, master/volume, pi/longtail, power/el34x4
    r.name = tr("My amp").toStdString();
    r.colour = colours()[0].toStdString();
    slot_ = target;
    recipe_.reset();
    selected_ = -1;
    localError_.clear();
    selectSlotInLaneA(target);
    apply(r);
    refresh();
}

void BuilderPage::setName(const juce::String& name) {
    if (!recipe_) return;
    auto text = name.trim();
    if (text.isEmpty()) text = tr("My amp");
    const std::string utf8 = text.toStdString();
    if (utf8 == recipe_->name) {
        name_.setText(text, juce::dontSendNotification);
        return;
    }
    sas::AmpRecipe next = *recipe_;
    next.name = utf8;
    apply(next);
}

void BuilderPage::clickColour(int i) {
    if (!recipe_ || i < 0 || i >= colours().size()) return;
    if (recipe_->colour == colours()[i].toStdString()) return;
    sas::AmpRecipe next = *recipe_;
    next.colour = colours()[i].toStdString();
    apply(next);
}

void BuilderPage::updateStatus() {
    juce::String text, tip;
    juce::Colour colour = look_.label();
    const auto st = recipe_ && slot_ >= 0 ? processor_.userAmpStatus(slot_) : UserAmpStatus{};
    if (recipe_ && slot_ >= 0 && check_ != nullptr && check_->slot == slot_) {
        text = tr(juce::String::fromUTF8(kChecking));
        tip = tr("The amp is checked on the full grid of knob settings before it goes to My amps; it keeps playing meanwhile.");
    } else if (recipe_ && slot_ >= 0 && localError_.isEmpty() && message_.isNotEmpty() && messageSlot_ == slot_ &&
               st.state != UserAmpStatus::State::Failed) {  // what the last save or update said (a refusal of the amp itself comes first)
        text = message_;
        tip = messageTip_.isNotEmpty() ? messageTip_ : message_;
        colour = messageColour_;
    } else if (recipe_ && slot_ >= 0) {
        if (localError_.isNotEmpty()) {
            text = tr("Not built:") + " " + localError_;
            tip = text;
            colour = kRefused;
        } else {
            using State = UserAmpStatus::State;
            tip = tr("Every change is built and checked; the amp plays the last version that passed.");
            if (st.state == State::Building) {
                text = tr(juce::String::fromUTF8("Building\xe2\x80\xa6"));
            } else if (st.state == State::Ready) {
                text = tr("Ready: stable, level matched");
                colour = kReady;
            } else if (st.state == State::Failed) {
                text = tr("Refused:") + " " + (st.reasons.empty() ? juce::String() : juce::String::fromUTF8(st.reasons.front().c_str()));
                colour = kRefused;
                juce::StringArray all;
                for (const auto& r : st.reasons) all.add(juce::String::fromUTF8(r.c_str()));
                tip = all.joinIntoString("\n");
            }
        }
    }
    if (status_.getText() != text) status_.setText(text, juce::dontSendNotification);
    status_.setColour(juce::Label::textColourId, colour);
    status_.setTooltip(tip);
}

void BuilderPage::rebuild() {
    const bool has = recipe_.has_value();
    for (juce::Component* c : std::initializer_list<juce::Component*>{&nameCaption_, &colourCaption_, &name_, &status_, &save_, &update_, &panelCaption_})
        c->setVisible(has);
    for (auto& s : swatches_) s->setVisible(has);
    emptyNote_.setVisible(!has);
    newAmp_.setVisible(!has);
    removeFromProject_.setVisible(slot_ >= 0 && (has || processor_.userSlotUnreadable(slot_)));
    removeFromProject_.setEnabled(check_ == nullptr);

    cards_.clear();
    plus_.clear();
    chips_.clear();
    chipIds_.clear();
    follower_.setVisible(false);
    remove_.setVisible(false);
    const bool gainSelected = has && selected_ >= 0 && selected_ < cardCount() && recipe_->blocks[std::size_t(selected_)].kind == "gain";
    for (juce::Component* c : std::initializer_list<juce::Component*>{&knobCaption_, &knobOn_, &knobFixed_}) c->setVisible(gainSelected);
    knobOn_.setToggleState(gainSelected && !cardFixed(selected_), juce::dontSendNotification);
    knobFixed_.setToggleState(gainSelected && cardFixed(selected_), juce::dontSendNotification);
    if (has) {
        if (!name_.hasKeyboardFocus(true)) name_.setText(juce::String::fromUTF8(recipe_->name.c_str()), juce::dontSendNotification);
        for (int i = 0; i < colours().size(); ++i) swatches_[std::size_t(i)]->setChosen(recipe_->colour == colours()[i].toStdString());
        auto later = [this](std::function<void(BuilderPage&)> f) {
            return [safe = juce::Component::SafePointer<BuilderPage>(this), f] {
                juce::MessageManager::callAsync([safe, f] {
                    if (safe) f(*safe);
                });
            };
        };
        for (int i = 0; i < cardCount(); ++i) {
            auto card = std::make_unique<Card>(look_, kindTitle(i), cardVariant(i), cardFixed(i));
            card->setSelected(i == selected_);
            card->onClick = later([i](BuilderPage& p) { p.clickCard(i); });  // it rebuilds the cards: after the card's own mouse handler
            addAndMakeVisible(*card);
            cards_.push_back(std::move(card));
            auto plus = std::make_unique<juce::TextButton>("+");
            plus->setTooltip(tr("Add a gain stage here"));
            plus->onClick = later([i](BuilderPage& p) { p.clickAdd(i); });
            addChildComponent(*plus);
            plus->setVisible(addVisible(i));
            plus_.push_back(std::move(plus));
        }
        follower_.setVisible(followerAddVisible());
        if (selected_ >= 0 && selected_ < cardCount()) {
            const auto& b = recipe_->blocks[std::size_t(selected_)];
            panelCaption_.setText(kindTitle(selected_).toUpperCase() + juce::String::fromUTF8("  \xc2\xb7  ") + tr("VARIANT"), juce::dontSendNotification);
            for (const auto* v : sas::embeddedBlocks().variants(b.kind)) {
                auto chip = std::make_unique<juce::TextButton>(tr(juce::String(v->label)));
                chip->setToggleState(v->id == b.variant, juce::dontSendNotification);
                chip->setColour(juce::TextButton::textColourOnId, readable(look_.accent()));
                const juce::String id(v->id);
                chip->onClick = later([id](BuilderPage& p) { p.clickVariant(id); });
                addAndMakeVisible(*chip);
                chips_.push_back(std::move(chip));
                chipIds_.push_back(v->id);
            }
            remove_.setButtonText(b.kind == "follower" ? tr("Remove follower") : tr("Remove stage"));
            remove_.setVisible(removeVisible(selected_));
        } else {
            panelCaption_.setText(tr("Click a block to choose its variant."), juce::dontSendNotification);
        }
    }
    updateLibraryButtons();
    resized();
    repaint();
}

void BuilderPage::resized() {
    arrows_.clear();
    auto area = getLocalBounds().reduced(16, 12);
    if (!recipe_) {
        auto mid = area.withSizeKeepingCentre(std::min(area.getWidth(), 640), 130);
        emptyNote_.setBounds(mid.removeFromTop(40));
        mid.removeFromTop(10);
        newAmp_.setBounds(mid.removeFromTop(30).withSizeKeepingCentre(std::max(140, newAmp_.getBestWidthForHeight(30) + 20), 30));
        mid.removeFromTop(10);
        // A slot the project could not read: it can only be removed.
        removeFromProject_.setBounds(mid.removeFromTop(30).withSizeKeepingCentre(std::max(140, removeFromProject_.getBestWidthForHeight(30) + 20), 30));
        return;
    }
    // The name and the colours.
    auto top = area.removeFromTop(28);
    const auto captionWidth = [](const juce::Label& l) {
        juce::GlyphArrangement ga;
        ga.addLineOfText(juce::Font(AmpLookAndFeel::font(10.5f, true, 0.12f)), l.getText(), 0.0f, 0.0f);
        return int(std::ceil(ga.getBoundingBox(0, -1, true).getWidth())) + 16;
    };
    nameCaption_.setBounds(top.removeFromLeft(captionWidth(nameCaption_)));
    name_.setBounds(top.removeFromLeft(std::min(260, top.getWidth() / 2)).reduced(0, 1));
    top.removeFromLeft(28);
    colourCaption_.setBounds(top.removeFromLeft(captionWidth(colourCaption_)));
    for (auto& s : swatches_) s->setBounds(top.removeFromLeft(26).withSizeKeepingCentre(26, 26));
    area.removeFromTop(14);

    // The buttons and the status line at the bottom.
    auto foot = area.removeFromBottom(30);
    if (removeFromProject_.isVisible()) {  // on the left, away from the library buttons
        const int w = removeFromProject_.getBestWidthForHeight(28) + 18;
        removeFromProject_.setBounds(foot.removeFromLeft(w).withSizeKeepingCentre(w, 28));
        foot.removeFromLeft(12);
    }
    for (auto* b : {&update_, &save_}) {
        b->setBounds(foot.removeFromRight(b->getBestWidthForHeight(28) + 18).withSizeKeepingCentre(b->getBestWidthForHeight(28) + 18, 28));
        foot.removeFromRight(8);
    }
    status_.setBounds(foot);
    area.removeFromBottom(10);

    // The cards in signal order, in as many rows as the width needs; a "+" right after a gain card, the follower's "+" before the stack.
    const int cardW = 118, cardH = 62, plusW = 26, arrowW = 22, rowGap = 12;
    struct Item {
        juce::Component* c;
        int w, h;
        bool button;
    };
    std::vector<Item> items;
    for (int i = 0; i < cardCount(); ++i) {
        if (follower_.isVisible() && recipe_->blocks[std::size_t(i)].kind == "stack")
            items.push_back({&follower_, follower_.getBestWidthForHeight(26) + 16, 26, true});
        items.push_back({cards_[std::size_t(i)].get(), cardW, cardH, false});
        if (plus_[std::size_t(i)]->isVisible()) items.push_back({plus_[std::size_t(i)].get(), plusW, plusW, true});
    }
    int x = area.getX(), y = area.getY();
    for (std::size_t k = 0; k < items.size(); ++k) {
        const auto& it = items[k];
        if (k > 0) {
            // A "+" sits next to the card before it; anything else gets an arrow from the item before.
            const bool joined = it.button || items[k - 1].button;
            const int gap = joined ? 6 : arrowW;
            if (x + gap + it.w > area.getRight()) {  // a new row: it starts with an arrow coming in
                x = area.getX();
                y += cardH + rowGap;
                arrows_.push_back(juce::Rectangle<float>(float(x), float(y), float(arrowW - 6), float(cardH)));
                x += arrowW;
            } else {
                if (!joined) arrows_.push_back(juce::Rectangle<float>(float(x + 3), float(y), float(arrowW - 6), float(cardH)));
                x += gap;
            }
        }
        it.c->setBounds(x, y + (cardH - it.h) / 2, it.w, it.h);
        x += it.w;
    }
    rowArea_ = juce::Rectangle<int>(area.getX(), area.getY(), area.getWidth(), y + cardH - area.getY());
    area.removeFromTop(rowArea_.getHeight() + 16);

    // The variants of the selected card.
    panelArea_ = area;
    auto inner = area.reduced(12, 10);
    // The caption row: the caption on the left; on the right "Remove" and, for a gain stage, the gain knob toggle before it (in the row
    // the caption leaves free, so the panel needs no row of its own for them).
    const bool rowButtons = knobOn_.isVisible() || remove_.isVisible();
    auto head = inner.removeFromTop(rowButtons ? 28 : 18);
    if (remove_.isVisible()) {
        const int w = remove_.getBestWidthForHeight(28) + 22;
        remove_.setBounds(head.removeFromRight(w));
        head.removeFromRight(24);
    }
    if (knobOn_.isVisible()) {
        for (auto* b : {&knobFixed_, &knobOn_}) b->setBounds(head.removeFromRight(std::max(64, b->getBestWidthForHeight(28) + 22)));
        juce::GlyphArrangement ga;
        ga.addLineOfText(juce::Font(AmpLookAndFeel::font(10.5f, true, 0.12f)), knobCaption_.getText(), 0.0f, 0.0f);
        knobCaption_.setBounds(head.removeFromRight(int(std::ceil(ga.getBoundingBox(0, -1, true).getWidth())) + 12));
        head.removeFromRight(12);
    }
    panelCaption_.setBounds(head);
    inner.removeFromTop(6);
    int cx = inner.getX(), cy = inner.getY();
    for (auto& chip : chips_) {
        const int w = chip->getBestWidthForHeight(28) + 22;
        if (cx > inner.getX() && cx + w > inner.getRight()) {
            cx = inner.getX();
            cy += 36;
        }
        chip->setBounds(cx, cy, std::min(w, inner.getWidth()), 28);
        cx += w + 8;
    }
}

void BuilderPage::paint(juce::Graphics& g) {
    if (!recipe_) return;
    // The panel of the variants.
    g.setColour(look_.panel().withAlpha(0.6f));
    g.fillRoundedRectangle(panelArea_.toFloat(), 8.0f);
    g.setColour(look_.panelEdge());
    g.drawRoundedRectangle(panelArea_.toFloat().reduced(0.5f), 8.0f, 1.0f);
    // The arrows of the signal path between the cards.
    g.setColour(look_.label().withAlpha(0.7f));
    for (const auto& a : arrows_) {
        const float cy = a.getCentreY();
        juce::Path p;
        p.addArrow(juce::Line<float>(a.getX(), cy, a.getRight(), cy), 1.6f, 7.0f, 6.0f);
        g.fillPath(p);
    }
}
