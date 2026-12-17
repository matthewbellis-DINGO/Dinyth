#include "LookAndFeel.h"

DinythLookAndFeel::DinythLookAndFeel()
{
    setColour (juce::ResizableWindow::backgroundColourId, Theme::nightTop);
    setColour (juce::PopupMenu::backgroundColourId, Theme::knobBodyDark);
    setColour (juce::PopupMenu::textColourId, Theme::text);
    setColour (juce::PopupMenu::headerTextColourId, Theme::panelTitle);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, Theme::magenta);
    setColour (juce::PopupMenu::highlightedTextColourId, Theme::text);
    setColour (juce::ComboBox::textColourId, Theme::text);
    setColour (juce::ComboBox::arrowColourId, Theme::orange);
    setColour (juce::TextButton::textColourOffId, Theme::text);
    setColour (juce::TextButton::textColourOnId, Theme::knobBodyDark);
    setColour (juce::Label::textColourId, Theme::text);
    setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::backgroundColourId, Theme::knobBodyDark);
    setColour (juce::TextEditor::textColourId, Theme::text);
    setColour (juce::TextEditor::outlineColourId, Theme::panelEdge);
    setColour (juce::TextEditor::focusedOutlineColourId, Theme::orange);
    setColour (juce::AlertWindow::backgroundColourId, Theme::knobBodyDark);
    setColour (juce::AlertWindow::textColourId, Theme::text);
    setColour (juce::AlertWindow::outlineColourId, Theme::panelEdge);
    setColour (juce::ScrollBar::thumbColourId, Theme::off);
}

void DinythLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                                          float startAngle, float endAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat().reduced (3.0f);
    const auto radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) / 2.0f;
    const auto centre = bounds.getCentre();
    const auto ringWidth = juce::jmax (3.0f, radius * 0.16f);
    const auto arcRadius = radius - ringWidth * 0.5f;
    const auto angle = startAngle + pos * (endAngle - startAngle);

    // The track the value runs along
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour (Theme::track);
    g.strokePath (track, juce::PathStrokeType (ringWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // The value, glowing in sunset colours. A bipolar knob fills from the middle.
    const auto bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0;
    const auto fromAngle = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;
    if (std::abs (angle - fromAngle) > 0.001f)
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, juce::jmin (fromAngle, angle),
                             juce::jmax (fromAngle, angle), true);
        g.setGradientFill (Theme::sunset ({ centre.x - radius, centre.y + radius }, { centre.x + radius, centre.y - radius }));
        g.strokePath (value, juce::PathStrokeType (ringWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // The knob
    const auto bodyRadius = radius - ringWidth - 3.0f;
    juce::ColourGradient body (Theme::knobBody.brighter (0.25f), centre.x, centre.y - bodyRadius,
                               Theme::knobBodyDark, centre.x, centre.y + bodyRadius, false);
    g.setGradientFill (body);
    g.fillEllipse (centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f);
    g.setColour (Theme::panelEdge.brighter (0.2f));
    g.drawEllipse (centre.x - bodyRadius, centre.y - bodyRadius, bodyRadius * 2.0f, bodyRadius * 2.0f, 1.0f);

    // The pointer
    const auto inner = bodyRadius * 0.25f;
    const auto outer = bodyRadius * 0.85f;
    const juce::Point<float> a (centre.x + inner * std::sin (angle), centre.y - inner * std::cos (angle));
    const juce::Point<float> b (centre.x + outer * std::sin (angle), centre.y - outer * std::cos (angle));
    g.setColour (slider.isEnabled() ? Theme::text : Theme::dimText);
    g.drawLine ({ a, b }, juce::jmax (2.0f, bodyRadius * 0.12f));
}

void DinythLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool highlighted, bool)
{
    // A small pill switch: lit up in orange when on
    auto bounds = button.getLocalBounds().toFloat().reduced (1.0f);
    const auto on = button.getToggleState();
    const auto pillHeight = juce::jmin (bounds.getHeight(), 18.0f);
    auto pill = bounds.removeFromLeft (pillHeight * 1.9f).withSizeKeepingCentre (pillHeight * 1.9f, pillHeight);

    g.setColour (on ? Theme::orange : Theme::off);
    g.fillRoundedRectangle (pill, pillHeight * 0.5f);
    if (highlighted)
    {
        g.setColour (Theme::text.withAlpha (0.25f));
        g.drawRoundedRectangle (pill, pillHeight * 0.5f, 1.0f);
    }
    const auto knobSize = pillHeight - 4.0f;
    const auto knobX = on ? pill.getRight() - knobSize - 2.0f : pill.getX() + 2.0f;
    g.setColour (on ? Theme::text : Theme::dimText);
    g.fillEllipse (knobX, pill.getY() + 2.0f, knobSize, knobSize);

    if (button.getButtonText().isNotEmpty())
    {
        g.setColour (on ? Theme::text : Theme::dimText);
        g.setFont (Theme::font (13.0f, true));
        g.drawText (button.getButtonText(), bounds.withTrimmedLeft (6.0f), juce::Justification::centredLeft, true);
    }
}

void DinythLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                              bool highlighted, bool down)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced (1.0f);
    const auto corner = bounds.getHeight() * 0.5f;
    const auto on = button.getToggleState();

    if (on)
        g.setGradientFill (Theme::sunset (bounds.getTopLeft(), bounds.getBottomRight()));
    else
        g.setColour (down ? Theme::off.brighter (0.2f) : (highlighted ? Theme::off : Theme::knobBody));
    g.fillRoundedRectangle (bounds, corner);

    g.setColour (on ? Theme::gold.withAlpha (0.6f) : Theme::panelEdge.brighter (highlighted ? 0.5f : 0.15f));
    g.drawRoundedRectangle (bounds, corner, 1.0f);
}

void DinythLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    g.setFont (getTextButtonFont (button, button.getHeight()));
    g.setColour (button.getToggleState() ? Theme::knobBodyDark : Theme::text);
    g.drawFittedText (button.getButtonText(), button.getLocalBounds().reduced (6, 2), juce::Justification::centred, 1);
}

juce::Font DinythLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return Theme::font (juce::jmin (15.0f, (float) buttonHeight * 0.5f), true);
}

void DinythLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box)
{
    const auto bounds = juce::Rectangle<int> (0, 0, width, height).toFloat().reduced (1.0f);
    g.setColour (Theme::knobBodyDark);
    g.fillRoundedRectangle (bounds, 6.0f);
    g.setColour (box.isMouseOver (true) ? Theme::orange : Theme::panelEdge.brighter (0.2f));
    g.drawRoundedRectangle (bounds, 6.0f, 1.0f);

    juce::Path arrow;
    const auto ax = (float) width - 16.0f;
    const auto ay = (float) height * 0.5f;
    arrow.addTriangle (ax - 4.0f, ay - 2.0f, ax + 4.0f, ay - 2.0f, ax, ay + 3.0f);
    g.setColour (Theme::orange);
    g.fillPath (arrow);
}

juce::Font DinythLookAndFeel::getComboBoxFont (juce::ComboBox&) { return Theme::font (14.0f, true); }

void DinythLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (8, 1, box.getWidth() - 28, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
    label.setJustificationType (juce::Justification::centredLeft);
}

juce::Font DinythLookAndFeel::getPopupMenuFont() { return Theme::font (15.0f); }

void DinythLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    g.fillAll (Theme::knobBodyDark);
    g.setColour (Theme::panelEdge);
    g.drawRect (0, 0, width, height);
}
