#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace theme {
const juce::Colour bg      { 0xff080a13 };
const juce::Colour panel   { 0xff101426 };
const juce::Colour panelHi { 0xff1a2038 };
const juce::Colour line    { 0xff262e4c };
const juce::Colour text    { 0xffdbe2ff };
const juce::Colour dim     { 0xff7682ab };
const juce::Colour purple  { 0xff9b5cff };
const juce::Colour blue    { 0xff2f8cff };
const juce::Colour green   { 0xff39ff9c };
const juce::Colour cyan    { 0xff3df2ff };
const juce::Colour red     { 0xffff3d6e };

inline juce::Font font (float h, bool bold = false)
{
    return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain));
}
// Soft raised card used for every section.
inline void card (juce::Graphics& g, juce::Rectangle<float> r, float radius = 14.0f)
{
    juce::Path p;
    p.addRoundedRectangle (r, radius);
    juce::DropShadow (juce::Colours::black.withAlpha (0.35f), 14, { 0, 4 }).drawForPath (g, p);
    g.setGradientFill ({ panel.brighter (0.06f), 0, r.getY(), panel.darker (0.12f), 0, r.getBottom(), false });
    g.fillPath (p);
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    g.strokePath (p, juce::PathStrokeType (1.0f));
}
} // namespace theme

class DrawnLookAndFeel : public juce::LookAndFeel_V4
{
public:
    DrawnLookAndFeel()
    {
        setColour (juce::Slider::textBoxTextColourId, theme::text);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::ComboBox::textColourId, theme::text);
        setColour (juce::PopupMenu::backgroundColourId, theme::panel);
        setColour (juce::PopupMenu::textColourId, theme::text);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, theme::purple.withAlpha (0.45f));
        setColour (juce::ScrollBar::thumbColourId, theme::purple.withAlpha (0.55f));
        setColour (juce::Label::textColourId, theme::dim);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
        const float r = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f;
        const auto c = area.getCentre();
        const float angle = a0 + pos * (a1 - a0);
        const auto accent = s.findColour (juce::Slider::rotarySliderFillColourId);

        const bool active = s.isMouseOverOrDragging();
        juce::Path track, value;
        track.addCentredArc (c.x, c.y, r - 3, r - 3, 0, a0, a1, true);
        value.addCentredArc (c.x, c.y, r - 3, r - 3, 0, a0, angle, true);
        const auto rounded = [] (float thickness) { return juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded); };
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.strokePath (track, rounded (3.0f));
        g.setColour (accent.withAlpha (active ? 0.22f : 0.12f));
        g.strokePath (value, rounded (9.0f));
        g.setColour (active ? accent.brighter (0.25f) : accent);
        g.strokePath (value, rounded (3.0f));

        const float body = r - 8.5f;
        g.setGradientFill ({ theme::panelHi.brighter (active ? 0.22f : 0.10f), c.x, c.y - body, theme::panel.darker (0.3f), c.x, c.y + body, false });
        g.fillEllipse (c.x - body, c.y - body, body * 2, body * 2);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawEllipse (c.x - body, c.y - body, body * 2, body * 2, 1.0f);
        const auto dot = c.getPointOnCircumference (body * 0.68f, angle);
        g.setColour (juce::Colours::white);
        g.fillEllipse (dot.x - 2.2f, dot.y - 2.2f, 4.4f, 4.4f);
    }

    // "hover" (0..1) is animated by the editor for smooth transitions.
    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool, bool down) override
    {
        const auto r = b.getLocalBounds().toFloat().reduced (2.0f);
        const auto accent = b.findColour (juce::TextButton::buttonOnColourId);
        const float hover = (float) b.getProperties().getWithDefault ("hover", 0.0);
        const bool on = b.getToggleState();
        const bool tile = b.getProperties().contains ("tile");
        const float radius = tile ? 11.0f : r.getHeight() * 0.5f;

        if (on)
        {
            g.setColour (accent.withAlpha (0.14f));
            g.fillRoundedRectangle (r.expanded (2.0f), radius + 2.0f);
            g.setGradientFill ({ accent.withAlpha (0.42f), 0, r.getY(), accent.withAlpha (0.14f), 0, r.getBottom(), false });
        }
        else g.setColour (juce::Colours::white.withAlpha (0.045f + 0.075f * hover));
        g.fillRoundedRectangle (r, radius);
        if (down) { g.setColour (accent.withAlpha (0.35f)); g.fillRoundedRectangle (r, radius); }
        g.setColour (on ? accent.withAlpha (0.9f) : accent.interpolatedWith (juce::Colours::white, 0.5f).withAlpha (0.08f + 0.3f * hover));
        g.drawRoundedRectangle (r, radius, 1.0f);

        if (tile) // colour bar under each effect name
        {
            const float barW = 14.0f + 12.0f * (on ? 1.0f : hover);
            g.setColour (accent.withAlpha (on ? 1.0f : 0.55f + 0.45f * hover));
            g.fillRoundedRectangle (r.getCentreX() - barW * 0.5f, r.getBottom() - 7.0f, barW, 3.0f, 1.5f);
        }
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        g.setFont (theme::font (12.0f, true));
        const bool on = b.getToggleState();
        g.setColour ((on ? juce::Colours::white : theme::text.withAlpha (0.8f)).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.35f));
        auto r = b.getLocalBounds().reduced (3, 1);
        if (b.getProperties().contains ("tile")) r.removeFromBottom (6);
        g.drawFittedText (b.getButtonText(), r, juce::Justification::centred, 1);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto r = juce::Rectangle<int> (w, h).toFloat().reduced (1.5f);
        g.setColour (juce::Colours::white.withAlpha (0.045f));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawRoundedRectangle (r, r.getHeight() * 0.5f, 1.0f);
        juce::Path p;
        p.addTriangle ((float) w - 16, h * 0.42f, (float) w - 8, h * 0.42f, (float) w - 12, h * 0.62f);
        g.setColour (theme::cyan);
        g.fillPath (p);
    }
};
