#include "AmpFace.h"

#include "I18n.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <algorithm>

#ifdef SAS_HAS_FACES
#include "BinaryData.h"
#endif

namespace {
juce::Image loadFace(const std::string& ampId, const char* name) {
#ifdef SAS_HAS_FACES
    int size = 0;
    const std::string resource = ampId + "_" + name + "_png";
    if (const char* data = BinaryData::getNamedResource(resource.c_str(), size)) return juce::ImageCache::getFromMemory(data, size);
#else
    juce::ignoreUnused(ampId, name);
#endif
    return {};
}
}  // namespace

// The knob: the artwork's knob image (pointing up), turned to the value.
class AmpFace::KnobLook final : public juce::LookAndFeel_V4 {
public:
    explicit KnobLook(juce::Image knob) : knob_(std::move(knob)) {}
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float startAngle, float endAngle, juce::Slider&) override {
        const auto b = juce::Rectangle<float>(float(x), float(y), float(w), float(h));
        const float a = startAngle + (endAngle - startAngle) * pos;
        const float k = std::min(b.getWidth() / float(knob_.getWidth()), b.getHeight() / float(knob_.getHeight()));
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImageTransformed(knob_, juce::AffineTransform::scale(k).rotated(a, b.getCentreX() - float(knob_.getWidth()) * k * 0.0f, b.getCentreY())
                                          .translated(b.getCentreX() - float(knob_.getWidth()) * k * 0.5f, b.getCentreY() - float(knob_.getHeight()) * k * 0.5f));
    }

private:
    juce::Image knob_;
};

// The knob of a drawn face: a black cap with a light pointer, inside a ring of eleven ticks (0 to 10) in the panel's ink.
class AmpFace::DrawnKnobLook final : public juce::LookAndFeel_V4 {
public:
    explicit DrawnKnobLook(juce::Colour ink) : ink_(ink) {}
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float startAngle, float endAngle, juce::Slider&) override {
        const auto b = juce::Rectangle<float>(float(x), float(y), float(w), float(h));
        const auto c = b.getCentre();
        const float outer = std::min(b.getWidth(), b.getHeight()) * 0.5f - 1.0f;
        const float tickIn = outer * 0.86f, cap = outer * 0.72f;
        g.setColour(ink_.withAlpha(0.75f));
        for (int t = 0; t <= 10; ++t) {
            const float a = startAngle + (endAngle - startAngle) * float(t) / 10.0f;
            const auto dir = juce::Point<float>(std::sin(a), -std::cos(a));
            g.drawLine(juce::Line<float>(c + dir * tickIn, c + dir * outer), t == 0 || t == 10 || t == 5 ? 1.6f : 1.0f);
        }
        // A shadow, the skirt and the cap.
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.fillEllipse(juce::Rectangle<float>(cap * 2.0f, cap * 2.0f).withCentre(c.translated(0.0f, cap * 0.08f + 1.0f)));
        g.setColour(juce::Colour(0xff0d0d0d));
        g.fillEllipse(juce::Rectangle<float>(cap * 2.0f, cap * 2.0f).withCentre(c));
        const auto top = juce::Rectangle<float>(cap * 1.5f, cap * 1.5f).withCentre(c);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff3a3a3a), top.getTopLeft(), juce::Colour(0xff121212), top.getBottomRight(), false));
        g.fillEllipse(top);
        g.setColour(juce::Colours::white.withAlpha(0.08f));
        g.drawEllipse(top, 1.0f);
        const float a = startAngle + (endAngle - startAngle) * pos;
        const auto dir = juce::Point<float>(std::sin(a), -std::cos(a));
        g.setColour(juce::Colour(0xfff1ece0));
        g.drawLine(juce::Line<float>(c + dir * cap * 0.25f, c + dir * cap * 0.95f), std::max(2.0f, cap * 0.12f));
    }

private:
    juce::Colour ink_;
};

bool AmpFace::available(const sas::AmpDef& def) {
    return def.faceplate.style == "image" && loadFace(def.id, "background").isValid() && loadFace(def.id, "knob").isValid();
}

AmpFace::AmpFace(juce::AudioProcessorValueTreeState& apvts, const sas::AmpDef& def) : AmpFace(apvts, def, false) {}

std::unique_ptr<AmpFace> AmpFace::drawn(juce::AudioProcessorValueTreeState& apvts, const sas::AmpDef& def) {
    return std::unique_ptr<AmpFace>(new AmpFace(apvts, def, true));
}

AmpFace::AmpFace(juce::AudioProcessorValueTreeState& apvts, const sas::AmpDef& def, bool drawn) : apvts_(apvts), drawn_(drawn) {
    if (drawn_) {
        name_ = juce::String(def.name);
        colour_ = juce::Colour(0xff000000u | def.theme.accent);
        ink_ = colour_.getPerceivedBrightness() > 0.55f ? juce::Colour(0xff1c1a17) : juce::Colour(0xfff4efe4);
        look_ = std::make_unique<DrawnKnobLook>(ink_);
    } else {
        plate_ = def.faceplate;
        background_ = loadFace(def.id, "background");
        knob_ = loadFace(def.id, "knob");
        look_ = std::make_unique<KnobLook>(knob_);
    }
    for (const auto& u : def.ui) {
        auto k = std::make_unique<Knob>();
        k->slider.setLookAndFeel(look_.get());
        k->slider.setRotaryParameters(juce::degreesToRadians(225.0f), juce::degreesToRadians(495.0f), true);
        k->slider.setPopupDisplayEnabled(true, true, nullptr);
        k->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, u.param, k->slider);
        if (drawn_) {
            // "GAIN 1" .. "GAIN 5": the word is translated, the number stays.
            const juce::String label(u.label);
            const juce::String number = label.fromLastOccurrenceOf(" ", false, false);
            k->label = label.startsWith("GAIN ") && number.isNotEmpty() && number.containsOnly("0123456789") ? tr("GAIN") + " " + number : tr(label);
            k->group = juce::String(u.group);
            k->slider.setTitle(k->label);
            k->slider.setMouseDragSensitivity(160);
            if (auto* param = apvts.getParameter(u.param)) k->slider.setDoubleClickReturnValue(true, param->convertFrom0to1(param->getDefaultValue()));
        }
        addAndMakeVisible(k->slider);
        knobs_.push_back(std::move(k));
    }
}

AmpFace::~AmpFace() {
    for (auto& k : knobs_) k->slider.setLookAndFeel(nullptr);
}

juce::Rectangle<float> AmpFace::artBounds() const {
    const auto b = getLocalBounds().toFloat();
    if (plate_.artW <= 0 || plate_.artH <= 0) return b;
    const float s = std::min(b.getWidth() / float(plate_.artW), b.getHeight() / float(plate_.artH));
    return juce::Rectangle<float>(float(plate_.artW) * s, float(plate_.artH) * s).withCentre(b.getCentre());
}

juce::Point<float> AmpFace::toScreen(std::pair<double, double> p) const {
    const auto a = artBounds();
    const float s = a.getWidth() / float(plate_.artW);
    return {a.getX() + float(p.first) * s, a.getY() + float(p.second) * s};
}

void AmpFace::resized() {
    if (drawn_) {
        layoutDrawn();
        return;
    }
    const float s = artBounds().getWidth() / float(plate_.artW);
    const float side = float(plate_.knobBox) * s;
    for (std::size_t i = 0; i < knobs_.size() && i < plate_.knobs.size(); ++i)
        knobs_[i]->slider.setBounds(juce::Rectangle<float>(side, side).withCentre(toScreen(plate_.knobs[i])).toNearestInt());
}

void AmpFace::paint(juce::Graphics& g) {
    if (drawn_) {
        paintDrawn(g);
        return;
    }
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    g.drawImage(background_, artBounds());
    // The jack in use is ringed in orange.
    const int active = int(apvts_.getRawParameterValue(ids::jack)->load() + 0.5f);
    const float r = float(plate_.jackRadius) * artBounds().getWidth() / float(plate_.artW);
    for (std::size_t i = 0; i < plate_.jacks.size(); ++i) {
        const auto& values = plate_.jackValues[i];
        if (std::find(values.begin(), values.end(), active) == values.end()) continue;
        const auto c = toScreen(plate_.jacks[i]);
        g.setColour(juce::Colour(0xffff5a2a));
        g.drawEllipse(c.x - r, c.y - r, r * 2.0f, r * 2.0f, 2.2f);
    }
}

int AmpFace::jackAt(juce::Point<int> pt) const {
    if (plate_.artW <= 0) return -1;
    const float r = float(plate_.jackRadius) * artBounds().getWidth() / float(plate_.artW);
    for (std::size_t i = 0; i < plate_.jacks.size(); ++i)
        if (pt.toFloat().getDistanceFrom(toScreen(plate_.jacks[i])) < r * 1.2f) return plate_.jackValues[i].front();
    return -1;
}

void AmpFace::mouseDown(const juce::MouseEvent& e) {
    const int jack = jackAt(e.getPosition());
    if (jack < 0) return;
    if (auto* p = apvts_.getParameter(ids::jack)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(float(jack)));
        p->endChangeGesture();
    }
    repaint();
}

// ------------------------------------------------------------------ the drawn face

namespace {
constexpr float kLabelSize = 11.5f, kSmallestLabel = 8.0f;
constexpr int kGroupGap = 18, kTitleRow = 16, kLabelRow = 16, kWidestCell = 104, kBiggestKnob = 72;
}  // namespace

juce::Font AmpFace::labelFont(int i) const {
    // The caption at its size; a long word for its cell (German, Russian) is set smaller, and squeezed only past the smallest size.
    const auto& k = *knobs_[std::size_t(i)];
    const float room = float(std::max(1, k.labelArea.getWidth()));
    juce::Font f(AmpLookAndFeel::font(kLabelSize, true, 0.08f));
    for (float size = kLabelSize; size >= kSmallestLabel; size -= 0.5f) {
        f = juce::Font(AmpLookAndFeel::font(size, true, size > 9.5f ? 0.08f : 0.0f));
        if (juce::GlyphArrangement::getStringWidth(f, k.label) <= room) return f;
    }
    const float w = juce::GlyphArrangement::getStringWidth(f, k.label);
    return f.withHorizontalScale(std::max(0.5f, room / std::max(1.0f, w) * 0.98f));
}

float AmpFace::labelTextWidth(int i) const { return juce::GlyphArrangement::getStringWidth(labelFont(i), knobs_[std::size_t(i)]->label); }

void AmpFace::layoutDrawn() {
    groups_.clear();
    // The panel's edge, then the name along the top.
    auto inner = getLocalBounds().reduced(20, 14);
    nameArea_ = inner.removeFromTop(38).withTrimmedRight(30);  // the pilot light sits at the right end
    inner.removeFromTop(10);
    if (knobs_.empty()) return;

    // The knobs in one row, in their groups (GAIN, TONE, OUTPUT), with a gap between groups; as wide as there is room for, centred.
    int groupCount = 1;
    for (std::size_t i = 1; i < knobs_.size(); ++i) groupCount += knobs_[i]->group != knobs_[i - 1]->group;
    const int n = int(knobs_.size());
    const int cell = std::min(kWidestCell, (inner.getWidth() - kGroupGap * (groupCount - 1)) / n);
    const int knob = std::max(24, std::min({kBiggestKnob, cell - 8, inner.getHeight() - kTitleRow - kLabelRow - 8}));
    const int rowWidth = cell * n + kGroupGap * (groupCount - 1);
    const int rowHeight = kTitleRow + 4 + knob + 2 + kLabelRow;
    auto row = juce::Rectangle<int>(rowWidth, rowHeight).withCentre(inner.getCentre());
    auto titles = row.removeFromTop(kTitleRow);
    row.removeFromTop(4);
    int x = row.getX();
    for (std::size_t i = 0; i < knobs_.size(); ++i) {
        auto& k = *knobs_[i];
        if (i > 0 && k.group != knobs_[i - 1]->group) x += kGroupGap;
        const auto cellArea = juce::Rectangle<int>(x, row.getY(), cell, row.getHeight());
        k.slider.setBounds(juce::Rectangle<int>(knob, knob).withCentre({cellArea.getCentreX(), cellArea.getY() + knob / 2}));
        k.labelArea = juce::Rectangle<int>(cellArea.getX() + 2, cellArea.getY() + knob + 2, cell - 4, kLabelRow);
        if (i == 0 || k.group != knobs_[i - 1]->group) groups_.push_back({tr(k.group), {x, titles.getY(), 0, titles.getHeight() + 4 + rowHeight - kTitleRow - 4}});
        auto& gr = groups_.back().area;
        gr.setRight(x + cell);
        x += cell;
    }
}

void AmpFace::paintDrawn(juce::Graphics& g) {
    const auto all = getLocalBounds().toFloat().reduced(2.0f);
    // The cabinet's edge, then the panel in the amp's colour, lit from above, with a fine piping inside.
    g.setColour(colour_.darker(1.2f));
    g.fillRoundedRectangle(all, 9.0f);
    const auto panel = all.reduced(3.0f);
    g.setGradientFill(juce::ColourGradient(colour_.brighter(0.14f), panel.getTopLeft(), colour_.darker(0.22f), panel.getBottomLeft(), false));
    g.fillRoundedRectangle(panel, 7.0f);
    g.setColour(ink_.withAlpha(0.22f));
    g.drawRoundedRectangle(panel.reduced(6.0f), 5.0f, 1.0f);

    // The name, and the pilot light at the right end of its line.
    g.setColour(ink_);
    g.setFont(juce::Font(AmpLookAndFeel::font(26.0f, true, 0.06f)));
    g.drawFittedText(name_, nameArea_, juce::Justification::centredLeft, 1, 0.6f);
    const auto lamp = juce::Rectangle<float>(14.0f, 14.0f).withCentre({float(nameArea_.getRight()) + 16.0f, float(nameArea_.getCentreY())});
    g.setColour(juce::Colour(0xffe8402a).withAlpha(0.35f));
    g.fillEllipse(lamp.expanded(4.0f));
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xffffb08a), lamp.getCentre().translated(-2.0f, -2.0f), juce::Colour(0xffb3200f), lamp.getBottomRight(), true));
    g.fillEllipse(lamp);
    g.setColour(ink_.withAlpha(0.3f));
    g.drawHorizontalLine(nameArea_.getBottom() + 5, float(nameArea_.getX()), float(getWidth() - 20));

    // Each group's title over a bracket, and each knob's caption under it.
    for (const auto& gr : groups_) {
        const auto t = gr.area.withHeight(kTitleRow);
        g.setColour(ink_.withAlpha(0.8f));
        g.setFont(juce::Font(AmpLookAndFeel::font(10.0f, true, 0.18f)));
        g.drawFittedText(gr.title, t, juce::Justification::centred, 1, 0.7f);
        const float y = float(t.getBottom()) + 1.0f;
        g.setColour(ink_.withAlpha(0.35f));
        g.drawLine(float(gr.area.getX()) + 6.0f, y, float(gr.area.getRight()) - 6.0f, y, 1.0f);
    }
    for (int i = 0; i < knobCount(); ++i) {
        const auto& k = *knobs_[std::size_t(i)];
        g.setColour(ink_);
        g.setFont(labelFont(i));
        g.drawText(k.label, k.labelArea, juce::Justification::centred, false);
    }
}
