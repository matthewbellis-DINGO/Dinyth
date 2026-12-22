#include "Controls.h"
#include "../Params.h"

//==============================================================================
juce::Point<int> Knob::preferredSize (Size s)
{
    switch (s)
    {
        case Size::small: return { 62, 74 };
        case Size::normal: return { 74, 88 };
        case Size::big: return { 104, 122 };
    }
    return { 74, 88 };
}

Knob::Knob (UiContext& context, const juce::String& paramID, Size s, const juce::String& label)
    : size (s), name (label.isNotEmpty() ? label : Params::shortName (paramID)), help (context, Params::helpFor (paramID))
{
    const auto preferred = preferredSize (s);
    setSize (preferred.x, preferred.y);
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    slider.setMouseDragSensitivity (220);
    slider.setVelocityBasedMode (false);
    addAndMakeVisible (slider);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (context.apvts, paramID, slider);

    param = context.apvts.getParameter (paramID);
    if (param != nullptr)
        slider.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

    slider.onValueChange = [this] { repaint(); };
    slider.onDragStart = [this] { repaint(); };
    slider.onDragEnd = [this] { repaint(); };
    addMouseListener (&help, true);
    addMouseListener (this, true);
}

Knob::~Knob()
{
    removeMouseListener (&help);
    removeMouseListener (this);
}

void Knob::resized()
{
    auto area = getLocalBounds();
    area.removeFromBottom (size == Size::big ? 22 : 18);
    slider.setBounds (area);
}

void Knob::mouseEnter (const juce::MouseEvent&)
{
    hovering = true;
    repaint();
}

void Knob::mouseExit (const juce::MouseEvent&)
{
    hovering = isMouseOver (true);
    repaint();
}

void Knob::mouseUp (const juce::MouseEvent& e)
{
    if (e.eventComponent == this && ! e.mouseWasDraggedSinceMouseDown() && nameArea().contains (e.getPosition()))
        startTyping();
}

void Knob::startTyping()
{
    if (param == nullptr || typing != nullptr)
        return;
    typing = std::make_unique<juce::TextEditor>();
    typing->setBounds (nameArea());
    typing->setJustification (juce::Justification::centred);
    typing->setIndents (1, 1);
    typing->setFont (Theme::font (13.0f, true));
    typing->setColour (juce::TextEditor::backgroundColourId, Theme::knobBodyDark);
    typing->setColour (juce::TextEditor::textColourId, Theme::gold);
    typing->setColour (juce::TextEditor::outlineColourId, Theme::gold);
    typing->setColour (juce::TextEditor::focusedOutlineColourId, Theme::gold);
    typing->setText (slider.getTextFromValue (slider.getValue()), false);
    addAndMakeVisible (*typing);
    typing->selectAll();
    // (the box can't be deleted from inside its own callback: do it just after)
    juce::Component::SafePointer<Knob> safe (this);
    auto finish = [safe] (bool keep) {
        juce::MessageManager::callAsync ([safe, keep] {
            if (safe != nullptr)
                safe->finishTyping (keep);
        });
    };
    typing->onReturnKey = [finish] { finish (true); };
    typing->onFocusLost = [finish] { finish (true); };
    typing->onEscapeKey = [finish] { finish (false); };
    if (isShowing())
        typing->grabKeyboardFocus();
}

void Knob::finishTyping (bool keep)
{
    if (typing == nullptr)
        return;
    const auto shown = slider.getTextFromValue (slider.getValue());
    const auto typed = typing->getText().trim();
    const auto text = typed.isEmpty() ? typed : Params::withUnit (typed, shown);
    typing.reset();
    repaint();
    if (! keep || text.isEmpty() || text == shown)
        return;
    const auto position = juce::jlimit (0.0f, 1.0f, param->getValueForText (text));
    // Words that aren't a value ("loud") change nothing
    if (! text.containsAnyOf ("0123456789") && ! param->getText (position, 64).equalsIgnoreCase (text))
        return;
    param->beginChangeGesture();
    param->setValueNotifyingHost (position);
    param->endChangeGesture();
}

void Knob::paint (juce::Graphics& g)
{
    if (typing != nullptr)
        return;
    const auto showValue = hovering || slider.isMouseButtonDown();
    const auto area = nameArea();
    g.setFont (Theme::font (size == Size::big ? 15.0f : (size == Size::small ? 12.0f : 13.0f), true));
    g.setColour (showValue ? Theme::gold : Theme::text);
    g.drawFittedText (showValue ? slider.getTextFromValue (slider.getValue()) : name, area, juce::Justification::centred, 1, 0.8f);
}

//==============================================================================
Segmented::Segmented (UiContext& context, const juce::String& paramID, juce::StringArray l)
    : labels (std::move (l)), help (context, Params::helpFor (paramID))
{
    param = context.apvts.getParameter (paramID);
    jassert (param != nullptr);
    if (labels.isEmpty())
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (param))
            labels = choice->choices;

    attachment = std::make_unique<juce::ParameterAttachment> (*param, [this] (float value) {
        index = juce::roundToInt (value);
        repaint();
    });
    attachment->sendInitialUpdate();
    addMouseListener (&help, true);
}

Segmented::~Segmented() { removeMouseListener (&help); }

int Segmented::segmentAt (juce::Point<int> p) const
{
    if (labels.isEmpty())
        return -1;
    return juce::jlimit (0, labels.size() - 1, p.x * labels.size() / juce::jmax (1, getWidth()));
}

void Segmented::mouseDown (const juce::MouseEvent& e)
{
    const auto i = segmentAt (e.getPosition());
    if (i >= 0)
        attachment->setValueAsCompleteGesture ((float) i);
}

void Segmented::mouseMove (const juce::MouseEvent& e)
{
    hover = segmentAt (e.getPosition());
    repaint();
}

void Segmented::mouseExit (const juce::MouseEvent&)
{
    hover = -1;
    repaint();
}

void Segmented::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
    const auto corner = juce::jmin (8.0f, bounds.getHeight() * 0.5f);
    g.setColour (Theme::knobBodyDark);
    g.fillRoundedRectangle (bounds, corner);

    const auto count = labels.size();
    const auto w = bounds.getWidth() / (float) juce::jmax (1, count);
    g.setFont (Theme::font (juce::jmin (13.0f, bounds.getHeight() * 0.5f), true));
    for (int i = 0; i < count; ++i)
    {
        auto cell = juce::Rectangle<float> (bounds.getX() + w * (float) i, bounds.getY(), w, bounds.getHeight()).reduced (2.0f);
        if (i == index)
        {
            g.setGradientFill (Theme::sunset (cell.getTopLeft(), cell.getBottomRight()));
            g.fillRoundedRectangle (cell, corner - 2.0f);
        }
        else if (i == hover)
        {
            g.setColour (Theme::off);
            g.fillRoundedRectangle (cell, corner - 2.0f);
        }
        g.setColour (i == index ? Theme::knobBodyDark : Theme::text);
        g.drawFittedText (labels[i], cell.toNearestInt(), juce::Justification::centred, 1, 0.7f);
    }
    g.setColour (Theme::panelEdge.brighter (0.2f));
    g.drawRoundedRectangle (bounds, corner, 1.0f);
}

//==============================================================================
Power::Power (UiContext& context, const juce::String& paramID, const juce::String& label)
    : help (context, Params::helpFor (paramID))
{
    setButtonText (label);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (context.apvts, paramID, *this);
    addMouseListener (&help, true);
}

Power::~Power() { removeMouseListener (&help); }

//==============================================================================
Choice::Choice (UiContext& context, const juce::String& paramID) : help (context, Params::helpFor (paramID))
{
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (context.apvts.getParameter (paramID)))
        addItemList (choice->choices, 1);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (context.apvts, paramID, *this);
    addMouseListener (&help, true);
}

Choice::~Choice() { removeMouseListener (&help); }

//==============================================================================
Panel::Panel (juce::String t, juce::String s) : title (std::move (t)), subtitle (std::move (s)) {}

void Panel::setPower (std::unique_ptr<Power> p)
{
    power = std::move (p);
    addAndMakeVisible (*power);
    resized();
}

void Panel::resized()
{
    if (power != nullptr)
        power->setBounds (getWidth() - 50, 7, 42, 20);
}

void Panel::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (Theme::panel);
    g.fillRoundedRectangle (bounds, 12.0f);
    g.setColour (Theme::panelEdge);
    g.drawRoundedRectangle (bounds, 12.0f, 1.0f);

    // A thin sunset line under the title
    auto header = getLocalBounds().reduced (12, 6).removeFromTop (22);
    g.setColour (Theme::panelTitle);
    g.setFont (Theme::font (14.0f, true));
    const auto titleText = title.toUpperCase();
    g.drawText (titleText, header, juce::Justification::centredLeft, true);

    if (subtitle.isNotEmpty())
    {
        const auto titleWidth = juce::GlyphArrangement::getStringWidthInt (Theme::font (14.0f, true), titleText);
        g.setColour (Theme::dimText);
        g.setFont (Theme::font (12.0f));
        g.drawText (subtitle, header.withTrimmedLeft (titleWidth + 10), juce::Justification::centredLeft, true);
    }

    g.setGradientFill (Theme::sunset ({ bounds.getX() + 12.0f, 0.0f }, { bounds.getRight() - 12.0f, 0.0f }));
    g.fillRect (juce::Rectangle<float> (bounds.getX() + 12.0f, 30.0f, bounds.getWidth() - 24.0f, 1.0f));
}
