#pragma once
// The Builder page (docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Plugin side"): the recipe of the user slot selected in lane A as
// a row of block cards in signal order (the kind and the variant of each). A click on a card lists the variants of its kind under the row; a
// click on one swaps the block. A "+" after a gain card adds a gain stage there (five at most; it comes fixed: no knob of its own), a
// "+ Follower" before the tone stack adds a cathode follower, and the selected gain stage (not the first) or follower can be removed. A
// selected gain stage has a "Gain knob" toggle (Knob / Fixed); a fixed stage's card has a small resistor in its corner. The name and the colour of the amp are edited
// above the row. Every change goes to the processor at once (setUserRecipe): it is built and validated in the background and the amp plays
// as soon as a version passes (the status line says where it stands), so there is no separate "Test" step. A change the builder refuses
// outright (a sixth gain pot) is shown in the status line and the slot is left alone.
// With no user slot selected the page offers "New amp": a small default amp in the first empty slot, selected in lane A.

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "UserAmpLibraryUi.h"
#include "UserAmps.h"
#include "sas/amp_builder.h"

class SasProcessor;
class AmpLookAndFeel;

class BuilderPage final : public juce::Component {
public:
    BuilderPage(SasProcessor& processor, const AmpLookAndFeel& look);
    ~BuilderPage() override;

    // The user slot shown (0 .. kUserSlots-1), -1 for none (the "New amp" view).
    void setSlot(int slot);
    int slot() const { return slot_; }
    // Reads the slot's newest recipe and status again (the editor calls it at its timer rate while the page is shown).
    void refresh();

    void paint(juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;

    // Every text the page can show, as written in the source (the keys of tr): the translation test goes through them. The power sections'
    // labels ("4 x EL34") are proper names and are left out.
    static juce::StringArray strings();
    // The colours a player can give an amp ("#rrggbb"); the first is a new amp's.
    static const juce::StringArray& colours();

    // For the tests (and what the clicks do). Cards are the recipe's blocks, by index.
    int cardCount() const { return recipe_ ? int(recipe_->blocks.size()) : 0; }
    juce::String cardKind(int i) const;
    juce::String cardVariant(int i) const;
    int selectedCard() const { return selected_; }
    int variantCount() const { return int(chips_.size()); }
    bool addVisible(int card) const;      // the "+" after that card
    bool removeVisible(int card) const;   // that card can be removed (a gain stage but the first, or the follower)
    bool followerAddVisible() const;
    bool newAmpVisible() const { return newAmp_.isVisible(); }
    bool newAmpEnabled() const { return newAmp_.isEnabled(); }
    juce::String newAmpTooltip() { return newAmp_.getTooltip(); }
    juce::String statusText() const { return status_.getText(); }
    void clickCard(int i);
    void clickVariant(const juce::String& variantId);  // a variant of the selected card's kind, by id ("hot")
    void clickAdd(int card);                            // a normal gain stage right after that card
    void clickRemove(int card);
    void clickFollower();                               // adds the cathode follower before the stack, or removes it
    // The "Gain knob" toggle of a selected gain card: "Knob" (the stage's gain is a knob of the amp) or "Fixed" (two resistors at the knob's
    // default, BlockInstance::fixedGain). A change goes through apply(); the edits of the parts that went are dropped (dropVanishedEdits).
    bool gainKnobToggleVisible() const { return knobOn_.isVisible(); }
    bool gainKnobShown() const { return knobOn_.getToggleState(); }  // the toggle's state: true = "Knob"
    bool cardFixed(int i) const;                                        // a fixed gain stage (its card shows a small marker)
    void clickGainKnob(bool knob);
    void clickNewAmp();
    void setName(const juce::String& name);
    void clickColour(int i);

    // "Save to My amps": the slot's recipe is first validated on the Full grid on the user amps' checking thread (seconds: the page says
    // "Checking for the library…" and the button is off meanwhile); one that fails is not saved (the reasons go to the status line). One that
    // passes goes to the library; when another amp there has its name, the player is asked: replace that one, save this as a new amp (a new
    // id and the name "<name> (2)", which the slot's copy takes too), or cancel. The result comes in through pollSave (the editor's timer, and
    // an async message as soon as the check ends).
    void clickSave();
    void pollSave();
    bool saving() const { return check_ != nullptr; }
    bool saveEnabled() const { return save_.isEnabled(); }
    // "Update from library": the library's version of the slot's amp (same id) replaces the project's copy, with its edits, after the player
    // confirms. Off (with a tip saying why) when the library has no amp with that id.
    void clickUpdate();
    bool updateEnabled() const { return update_.isEnabled(); }
    juce::String updateTooltip() { return update_.getTooltip(); }
    // "Remove from project": after the player confirms, the slot is emptied (its recipe and edits leave the project; a My amps file is not
    // touched) and the page shows "New amp" for it. Shown for a slot that holds an amp, or one the project could not read.
    void clickRemoveFromProject();
    bool removeFromProjectVisible() const { return removeFromProject_.isVisible(); }
    bool removeFromProjectEnabled() const { return removeFromProject_.isEnabled(); }
    juce::String statusTooltip() { return status_.getTooltip(); }
    // The library the page checks "Update from library" against: the editor's view, shared (the page never reads the folder itself).
    void setLibrary(const UserAmpLibraryUi::LibraryView* view) {
        library_ = view;
        updateLibraryButtons();
    }
    // The library view changed (the editor calls it after it read the library again).
    void refreshLibrary();
    std::function<void()> onLibraryChanged;  // after a save, or an update that found the file bad: the editor reads the library again

    // For the tests: answers for the dialogs (none: the dialog is shown), and a replacement for the Full check.
    enum class NameClash { Replace, SaveAsNew, Cancel };
    void setNameClashAnswer(std::optional<NameClash> a) { nameClashAnswer_ = a; }
    void setUpdateConfirmAnswer(std::optional<bool> a) { updateAnswer_ = a; }
    void setRemoveConfirmAnswer(std::optional<bool> a) { removeAnswer_ = a; }
    void setFullCheck(std::function<UserAmpStatus(const sas::AmpRecipe&)> check) { fullCheck_ = std::move(check); }

private:
    struct SaveCheck;
    void finishSave(const sas::AmpRecipe& checked, int slot, const UserAmpStatus& verdict);
    void saveToLibrary(sas::AmpRecipe recipe, int slot, std::optional<NameClash> clash);
    void askNameClash(const std::string& ampName, std::function<void(NameClash)> answer);
    void doUpdate();
    void setMessage(int slot, const juce::String& text, juce::Colour colour, const juce::String& tip = {});
    void updateLibraryButtons();
    class Card;
    class Swatch;

    // Builds `next`; when the builder takes it, it becomes the slot's newest recipe (and is validated in the background). When it refuses,
    // the reason goes to the status line and nothing changes. True when taken.
    bool apply(const sas::AmpRecipe& next);
    void rebuild();        // the cards, "+" buttons and chips from recipe_
    void updateStatus();
    void restyle();
    void selectSlotInLaneA(int slot);
    int newAmpSlot() const;  // where "New amp" puts the amp: the selected slot if empty, else the first empty one; -1 when all are in use
    void updateNewAmp();     // "New amp" is disabled (with a tip saying why) when every slot holds an amp
    juce::String kindTitle(int i) const;  // "Input", "Stage 2", ...
    int gainCount() const;

    SasProcessor& processor_;
    const AmpLookAndFeel& look_;
    int slot_ = -1;
    std::optional<sas::AmpRecipe> recipe_;  // the slot's newest recipe, as the page shows it
    int selected_ = -1;
    juce::String localError_;  // the builder's reason for refusing the last change; cleared by the next change it takes
    // What the last save or update said (for the slot `messageSlot_`); cleared by the next change of the recipe.
    juce::String message_, messageTip_;
    juce::Colour messageColour_;
    int messageSlot_ = -1;
    std::shared_ptr<SaveCheck> check_;  // the Full check of "Save to My amps" running; null when none
    const UserAmpLibraryUi::LibraryView* library_ = nullptr;  // the editor's; null: nothing is in the library
    std::optional<NameClash> nameClashAnswer_;
    std::optional<bool> updateAnswer_, removeAnswer_;
    void doRemoveFromProject();
    void updateRemoveFromProject();  // shown for a slot that holds an amp (or unreadable text); off while a save check runs
    std::function<UserAmpStatus(const sas::AmpRecipe&)> fullCheck_;

    juce::Label nameCaption_, colourCaption_, panelCaption_, status_, emptyNote_, knobCaption_;
    juce::TextButton knobOn_, knobFixed_;  // the "Gain knob" toggle of a selected gain card
    juce::TextEditor name_;
    std::vector<std::unique_ptr<Swatch>> swatches_;
    std::vector<std::unique_ptr<Card>> cards_;
    std::vector<std::unique_ptr<juce::TextButton>> plus_;  // one per card; shown after a gain card while there are fewer than five
    juce::TextButton follower_, remove_, save_, update_, newAmp_, removeFromProject_;
    std::vector<std::unique_ptr<juce::TextButton>> chips_;
    std::vector<std::string> chipIds_;
    std::vector<juce::Rectangle<float>> arrows_;  // where resized() put the arrows between the cards
    juce::Rectangle<int> panelArea_, rowArea_;
};
