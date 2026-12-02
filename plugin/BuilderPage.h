#pragma once
// The Builder page (docs/superpowers/specs/2026-11-30-amp-builder-design.md, "Plugin side"): the recipe of the user slot selected in lane A as
// a row of block cards in signal order (the kind and the variant of each). A click on a card lists the variants of its kind under the row; a
// click on one swaps the block. A "+" after a gain card adds a gain stage there (five at most), a "+ Follower" before the tone stack adds a
// cathode follower, and the selected gain stage (not the first) or follower can be removed. The name and the colour of the amp are edited
// above the row. Every change goes to the processor at once (setUserRecipe): it is built and validated in the background and the amp plays
// as soon as a version passes (the status line says where it stands), so there is no separate "Test" step. A change the builder refuses
// outright (a sixth gain pot) is shown in the status line and the slot is left alone.
// With no user slot selected the page offers "New amp": a small default amp in the first empty slot, selected in lane A.

#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <optional>
#include <vector>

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
    void clickNewAmp();
    void setName(const juce::String& name);
    void clickColour(int i);

private:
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

    juce::Label nameCaption_, colourCaption_, panelCaption_, status_, emptyNote_;
    juce::TextEditor name_;
    std::vector<std::unique_ptr<Swatch>> swatches_;
    std::vector<std::unique_ptr<Card>> cards_;
    std::vector<std::unique_ptr<juce::TextButton>> plus_;  // one per card; shown after a gain card while there are fewer than five
    juce::TextButton follower_, remove_, save_, update_, newAmp_;
    std::vector<std::unique_ptr<juce::TextButton>> chips_;
    std::vector<std::string> chipIds_;
    std::vector<juce::Rectangle<float>> arrows_;  // where resized() put the arrows between the cards
    juce::Rectangle<int> panelArea_, rowArea_;
};
