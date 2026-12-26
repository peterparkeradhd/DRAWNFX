#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace theme {
const juce::Colour bg      { 0xff070a14 };
const juce::Colour panel   { 0xff0e1324 };
const juce::Colour panelHi { 0xff171e36 };
const juce::Colour line    { 0xff252e4e };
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
        setColour (juce::ScrollBar::thumbColourId, theme::purple.withAlpha (0.7f));
        setColour (juce::Label::textColourId, theme::dim);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
        const float r = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f;
        const auto c = area.getCentre();
        const float angle = a0 + pos * (a1 - a0);
        const auto accent = s.findColour (juce::Slider::rotarySliderFillColourId);

        juce::Path track, value;
        track.addCentredArc (c.x, c.y, r - 2, r - 2, 0, a0, a1, true);
        value.addCentredArc (c.x, c.y, r - 2, r - 2, 0, a0, angle, true);
        const juce::PathStrokeType stroke (3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour (theme::line);
        g.strokePath (track, stroke);
        g.setColour (accent.withAlpha (0.25f));
        g.strokePath (value, juce::PathStrokeType (8.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (accent);
        g.strokePath (value, stroke);

        const float body = r - 8;
        g.setGradientFill ({ theme::panelHi.brighter (0.15f), c.x, c.y - body, theme::bg, c.x, c.y + body, false });
        g.fillEllipse (c.x - body, c.y - body, body * 2, body * 2);
        g.setColour (theme::line);
        g.drawEllipse (c.x - body, c.y - body, body * 2, body * 2, 1.0f);
        g.setColour (theme::text);
        g.drawLine ({ c.getPointOnCircumference (body * 0.35f, angle), c.getPointOnCircumference (body * 0.85f, angle) }, 2.2f);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        const auto r = b.getLocalBounds().toFloat().reduced (1.5f);
        const auto accent = b.findColour (juce::TextButton::buttonOnColourId);
        const bool on = b.getToggleState();
        auto fill = on ? accent.withAlpha (0.28f) : theme::panelHi;
        if (over) fill = fill.brighter (0.12f);
        if (down) fill = accent.withAlpha (0.45f);
        g.setColour (fill);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (on ? accent : theme::line);
        g.drawRoundedRectangle (r, 6.0f, on ? 1.6f : 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        g.setFont (theme::font (12.5f, true));
        const auto accent = b.findColour (juce::TextButton::buttonOnColourId);
        g.setColour ((b.getToggleState() ? accent.brighter (0.5f) : theme::text).withAlpha (b.isEnabled() ? 1.0f : 0.35f));
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (3, 1), juce::Justification::centred, 1);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        const auto r = juce::Rectangle<int> (w, h).toFloat().reduced (1.5f);
        g.setColour (theme::panelHi);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (theme::line);
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
        juce::Path p;
        p.addTriangle ((float) w - 16, h * 0.42f, (float) w - 8, h * 0.42f, (float) w - 12, h * 0.62f);
        g.setColour (theme::cyan);
        g.fillPath (p);
    }
};
