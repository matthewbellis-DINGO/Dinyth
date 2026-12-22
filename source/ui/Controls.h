#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "Theme.h"

class PluginProcessor;

// What every control needs: the settings, and a way to explain itself in the help bar
struct UiContext
{
    PluginProcessor& processor;
    juce::AudioProcessorValueTreeState& apvts;
    std::function<void (const juce::String&)> showHelp;
};

// Shows a control's help text while the mouse is over it (and any of its children)
class HelpHover : public juce::MouseListener
{
public:
    HelpHover (UiContext& c, juce::String t) : context (c), text (std::move (t)) {}
    void mouseEnter (const juce::MouseEvent&) override { context.showHelp (text); }
    void mouseExit (const juce::MouseEvent&) override { context.showHelp ({}); }
    void setText (juce::String t) { text = std::move (t); }

private:
    UiContext& context;
    juce::String text;
};

// A knob with its name underneath. Shows the value while you hover or turn it.
// Double-click puts it back to where it started. Click its name to type a value.
class Knob : public juce::Component
{
public:
    enum class Size { small, normal, big };

    Knob (UiContext&, const juce::String& paramID, Size = Size::normal, const juce::String& label = {});
    ~Knob() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseEnter (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    // Type a value in place of the name: Enter sets it, Escape changes nothing
    void startTyping();
    juce::TextEditor* typingBox() const { return typing.get(); }
    void finishTyping (bool keep);

    // The size this knob wants to be
    static juce::Point<int> preferredSize (Size);

    juce::Slider slider;

private:
    Size size;
    juce::String name;
    bool hovering = false;
    juce::Rectangle<int> nameArea() const { return getLocalBounds().removeFromBottom (size == Size::big ? 22 : 18); }
    juce::RangedAudioParameter* param = nullptr;
    std::unique_ptr<juce::TextEditor> typing;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    HelpHover help;
};

// A row of buttons for picking one choice (Poly / Mono / Legato...)
class Segmented : public juce::Component
{
public:
    Segmented (UiContext&, const juce::String& paramID, juce::StringArray labels = {});
    ~Segmented() override;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    int getIndex() const { return index; }

private:
    int segmentAt (juce::Point<int>) const;

    juce::RangedAudioParameter* param = nullptr;
    juce::StringArray labels;
    int index = 0, hover = -1;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    HelpHover help;
};

// An on/off switch
class Power : public juce::ToggleButton
{
public:
    Power (UiContext&, const juce::String& paramID, const juce::String& label = {});
    ~Power() override;

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
    HelpHover help;
};

// A drop-down list for a choice with lots of options
class Choice : public juce::ComboBox
{
public:
    Choice (UiContext&, const juce::String& paramID);
    ~Choice() override;

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment;
    HelpHover help;
};

// A rounded box with a title, that groups controls
class Panel : public juce::Component
{
public:
    explicit Panel (juce::String title, juce::String subtitle = {});
    void paint (juce::Graphics&) override;
    void resized() override;

    // Puts an on/off switch next to the title
    void setPower (std::unique_ptr<Power>);

    // The area under the title, for controls
    juce::Rectangle<int> content() const { return getLocalBounds().reduced (12, 8).withTrimmedTop (26); }

private:
    juce::String title, subtitle;
    std::unique_ptr<Power> power;
};

// A small caption drawn in the panel (e.g. "Octave")
class Caption : public juce::Component
{
public:
    explicit Caption (juce::String t) : text (std::move (t)) { setInterceptsMouseClicks (false, false); }
    void paint (juce::Graphics& g) override
    {
        g.setColour (Theme::dimText);
        g.setFont (Theme::font (12.0f, true));
        g.drawText (text, getLocalBounds(), juce::Justification::centredLeft, true);
    }

private:
    juce::String text;
};
