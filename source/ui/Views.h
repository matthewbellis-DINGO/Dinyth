#pragma once

#include "Controls.h"

// The oscilloscope: draws the sound coming out, so you can see what the knobs do to it
class Scope : public juce::Component, private juce::Timer
{
public:
    explicit Scope (PluginProcessor&);
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    PluginProcessor& processor;
    std::vector<float> samples;
};

// Draws the shape of an envelope from its four settings, and updates as they change
class EnvelopeView : public juce::Component, private juce::Timer
{
public:
    EnvelopeView (juce::AudioProcessorValueTreeState&, juce::String attack, juce::String decay,
                  juce::String sustain, juce::String release);
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    juce::AudioProcessorValueTreeState& apvts;
    juce::String ids[4];
    float last[4] {};
};

// Draws the LFO's shape
class LfoView : public juce::Component, private juce::Timer
{
public:
    explicit LfoView (juce::AudioProcessorValueTreeState&);
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    juce::AudioProcessorValueTreeState& apvts;
    int shape = -1;
};

// The strip along the bottom that explains whatever the mouse is over
class HelpBar : public juce::Component
{
public:
    void setText (const juce::String&);
    void paint (juce::Graphics&) override;

private:
    juce::String text;
};
