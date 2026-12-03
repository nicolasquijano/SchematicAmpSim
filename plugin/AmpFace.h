#pragma once
// The front of an amp drawn on the Amp page. A factory amp's comes from the artwork in amps/<id>/face/ (background.png and knob.png, see
// sas::FaceplateDef): the panel image fills the area, the knobs are the plugin parameters drawn as the rotated knob image, and the input jacks
// (when there are several) select the jack parameter. Original artwork: no logos and no names of makers.
// A user amp (the Amp Builder's) has no artwork: its face is drawn in code (see drawn()).

#include <juce_audio_processors/juce_audio_processors.h>

#include <memory>
#include <vector>

#include "sas/amp_def.h"

class AmpFace final : public juce::Component {
public:
    AmpFace(juce::AudioProcessorValueTreeState& apvts, const sas::AmpDef& def);
    ~AmpFace() override;
    // True when `def` asks for a faceplate and this build carries its images.
    static bool available(const sas::AmpDef& def);
    // The generic face of a user amp, drawn in code: a panel in the amp's colour (its theme accent, the recipe's colour), its name and the knobs
    // of its `ui` in their groups, labelled from `ui`. The name and the labels are dark on a light panel and light on a dark one.
    static std::unique_ptr<AmpFace> drawn(juce::AudioProcessorValueTreeState& apvts, const sas::AmpDef& def);
    bool isDrawn() const { return drawn_; }
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;

    // For the tests (a drawn face).
    int knobCount() const { return int(knobs_.size()); }
    juce::Slider& knob(int i) { return knobs_[std::size_t(i)]->slider; }
    juce::String knobLabel(int i) const { return knobs_[std::size_t(i)]->label; }
    juce::Rectangle<int> labelBounds(int i) const { return knobs_[std::size_t(i)]->labelArea; }
    float labelTextWidth(int i) const;  // the width the label takes as it is drawn
    juce::String nameText() const { return name_; }
    juce::Rectangle<int> nameBounds() const { return nameArea_; }
    juce::Colour inkColour() const { return ink_; }
    juce::Colour panelColour() const { return colour_; }

private:
    class KnobLook;
    class DrawnKnobLook;
    struct Knob {
        juce::Slider slider{juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox};
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        juce::String label, group;        // a drawn face's caption (translated) and the group it sits in
        juce::Rectangle<int> labelArea;   // where a drawn face writes the caption
    };
    struct Group {
        juce::String title;
        juce::Rectangle<int> area;  // the knobs and their captions; the title is written above it
    };
    AmpFace(juce::AudioProcessorValueTreeState& apvts, const sas::AmpDef& def, bool drawn);
    juce::Rectangle<float> artBounds() const;                    // where the artwork lands in this component
    juce::Point<float> toScreen(std::pair<double, double> p) const;
    int jackAt(juce::Point<int> p) const;
    void layoutDrawn();
    void paintDrawn(juce::Graphics&);
    juce::Font labelFont(int i) const;  // the caption's font, narrowed when the word is long for its cell

    juce::AudioProcessorValueTreeState& apvts_;
    sas::FaceplateDef plate_;
    juce::Image background_, knob_;
    std::vector<std::unique_ptr<Knob>> knobs_;
    std::unique_ptr<juce::LookAndFeel_V4> look_;
    // A drawn face.
    bool drawn_ = false;
    juce::String name_;
    juce::Colour colour_, ink_;
    juce::Rectangle<int> nameArea_;
    std::vector<Group> groups_;
};
