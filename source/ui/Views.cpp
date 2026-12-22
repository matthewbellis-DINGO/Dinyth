#include "Views.h"
#include "../PluginProcessor.h"

//==============================================================================
Scope::Scope (PluginProcessor& p) : processor (p)
{
    setInterceptsMouseClicks (false, false);
    startTimerHz (30);
}

void Scope::timerCallback()
{
    // Only while it's on screen (its page is open and the window is showing)
    if (! isShowing())
        return;
    processor.copyScope (samples);
    repaint();
}

void Scope::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (Theme::knobBodyDark);
    g.fillRoundedRectangle (bounds, 10.0f);

    // Faint grid lines
    g.setColour (Theme::track.withAlpha (0.6f));
    for (int i = 1; i < 4; ++i)
        g.drawHorizontalLine ((int) (bounds.getY() + bounds.getHeight() * (float) i / 4.0f), bounds.getX() + 6.0f, bounds.getRight() - 6.0f);

    if (samples.size() < 1024)
        return;

    // Start on a rising zero crossing, so the wave stands still instead of scrolling
    const int shown = 700;
    int start = 0;
    for (int i = (int) samples.size() - shown - 1; i > 1; --i)
        if (samples[(size_t) i - 1] < 0.0f && samples[(size_t) i] >= 0.0f)
        {
            start = i;
            break;
        }

    float peak = 0.05f;
    for (int i = 0; i < shown; ++i)
        peak = juce::jmax (peak, std::abs (samples[(size_t) (start + i)]));
    const auto scale = 0.85f / peak;

    juce::Path wave;
    const auto midY = bounds.getCentreY();
    const auto halfHeight = bounds.getHeight() * 0.42f;
    for (int i = 0; i < shown; ++i)
    {
        const auto x = bounds.getX() + 6.0f + (bounds.getWidth() - 12.0f) * (float) i / (float) (shown - 1);
        const auto y = midY - samples[(size_t) (start + i)] * scale * halfHeight;
        if (i == 0)
            wave.startNewSubPath (x, y);
        else
            wave.lineTo (x, y);
    }

    g.setColour (Theme::pink.withAlpha (0.25f));
    g.strokePath (wave, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved));
    g.setGradientFill (Theme::sunset (bounds.getTopLeft(), bounds.getTopRight()));
    g.strokePath (wave, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved));
}

//==============================================================================
EnvelopeView::EnvelopeView (juce::AudioProcessorValueTreeState& state, juce::String a, juce::String d,
                            juce::String s, juce::String r)
    : apvts (state)
{
    ids[0] = std::move (a);
    ids[1] = std::move (d);
    ids[2] = std::move (s);
    ids[3] = std::move (r);
    setInterceptsMouseClicks (false, false);
    for (int i = 0; i < 4; ++i)
        last[i] = apvts.getRawParameterValue (ids[i])->load();
    startTimerHz (15);
}

void EnvelopeView::timerCallback()
{
    bool changed = false;
    for (int i = 0; i < 4; ++i)
    {
        const auto v = apvts.getRawParameterValue (ids[i])->load();
        changed = changed || ! juce::approximatelyEqual (v, last[i]);
        last[i] = v;
    }
    if (changed)
        repaint();
}

void EnvelopeView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (Theme::knobBodyDark);
    g.fillRoundedRectangle (bounds, 10.0f);

    // Times are drawn on a squashed scale so short and long settings both read well
    auto width = [] (float seconds) { return std::sqrt (juce::jmax (0.0f, seconds)); };
    const auto attack = width (last[0]), decay = width (last[1]), release = width (last[3]);
    const auto hold = 0.6f;
    const auto total = attack + decay + hold + release + 0.0001f;

    const auto area = bounds.reduced (10.0f, 10.0f);
    auto xAt = [&] (float t) { return area.getX() + area.getWidth() * t / total; };
    const auto top = area.getY();
    const auto bottom = area.getBottom();
    const auto sustainY = bottom - area.getHeight() * last[2];

    juce::Path p;
    p.startNewSubPath (xAt (0.0f), bottom);
    p.quadraticTo (xAt (attack * 0.4f), top + (bottom - top) * 0.25f, xAt (attack), top);
    p.quadraticTo (xAt (attack + decay * 0.25f), sustainY, xAt (attack + decay), sustainY);
    p.lineTo (xAt (attack + decay + hold), sustainY);
    p.quadraticTo (xAt (attack + decay + hold + release * 0.2f), bottom, xAt (total), bottom);

    auto fill = p;
    fill.lineTo (xAt (0.0f), bottom);
    fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (Theme::pink.withAlpha (0.35f), 0.0f, top, Theme::violet.withAlpha (0.05f), 0.0f, bottom, false));
    g.fillPath (fill);
    g.setGradientFill (Theme::sunset (area.getBottomLeft(), area.getTopRight()));
    g.strokePath (p, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setColour (Theme::dimText);
    g.setFont (Theme::font (11.0f, true));
    const auto labels = juce::StringArray { "A", "D", "S", "R" };
    const float marks[4] = { attack * 0.5f, attack + decay * 0.5f, attack + decay + hold * 0.5f, attack + decay + hold + release * 0.5f };
    for (int i = 0; i < 4; ++i)
        g.drawText (labels[i], juce::Rectangle<float> (xAt (marks[i]) - 8.0f, bottom - 14.0f, 16.0f, 14.0f), juce::Justification::centred);
}

//==============================================================================
LfoView::LfoView (juce::AudioProcessorValueTreeState& state) : apvts (state)
{
    setInterceptsMouseClicks (false, false);
    shape = juce::roundToInt (apvts.getRawParameterValue (Params::ID::lfoShape)->load());
    startTimerHz (10);
}

void LfoView::timerCallback()
{
    const auto s = juce::roundToInt (apvts.getRawParameterValue (Params::ID::lfoShape)->load());
    if (s != shape)
    {
        shape = s;
        repaint();
    }
}

void LfoView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (Theme::knobBodyDark);
    g.fillRoundedRectangle (bounds, 10.0f);
    const auto area = bounds.reduced (10.0f, 12.0f);

    g.setColour (Theme::track);
    g.drawHorizontalLine ((int) area.getCentreY(), area.getX(), area.getRight());

    // Two cycles of the chosen shape. The random ones use fixed made-up values.
    const float randoms[] = { 0.6f, -0.3f, 0.9f, -0.8f, 0.1f, -0.5f, 0.7f, -0.1f, 0.4f };
    auto value = [&] (float t) -> float {
        const auto cycle = t * 2.0f;
        const auto phase = cycle - std::floor (cycle);
        const auto index = (int) std::floor (t * 8.0f);
        switch (shape)
        {
            case 0: return phase < 0.5f ? 4.0f * phase - 1.0f : 3.0f - 4.0f * phase;
            case 1: return std::sin (juce::MathConstants<float>::twoPi * phase);
            case 2: return 1.0f - 2.0f * phase;
            case 3: return 2.0f * phase - 1.0f;
            case 4: return phase < 0.5f ? 1.0f : -1.0f;
            case 5: return randoms[juce::jlimit (0, 8, index)];
            case 6:
            {
                const auto f = t * 8.0f - std::floor (t * 8.0f);
                const auto a = randoms[juce::jlimit (0, 8, index)];
                const auto b = randoms[juce::jlimit (0, 8, index + 1)];
                return a + (b - a) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * f));
            }
            default: return 0.0f;
        }
    };

    juce::Path p;
    const int points = 240;
    for (int i = 0; i <= points; ++i)
    {
        const auto t = (float) i / (float) points;
        const auto x = area.getX() + area.getWidth() * t;
        const auto y = area.getCentreY() - value (juce::jmin (t, 0.9999f)) * area.getHeight() * 0.45f;
        if (i == 0)
            p.startNewSubPath (x, y);
        else
            p.lineTo (x, y);
    }
    g.setGradientFill (Theme::sunset (area.getBottomLeft(), area.getTopRight()));
    g.strokePath (p, juce::PathStrokeType (2.0f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
}

//==============================================================================
void HelpBar::setText (const juce::String& t)
{
    if (t != text)
    {
        text = t;
        repaint();
    }
}

void HelpBar::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (Theme::knobBodyDark.withAlpha (0.9f));
    g.fillRect (bounds);
    g.setGradientFill (Theme::sunset (bounds.getTopLeft(), bounds.getTopRight()));
    g.fillRect (bounds.withHeight (1.0f));

    const auto shown = text.isNotEmpty() ? text
                                         : juce::String ("Hover over any control to see what it does.  Drag knobs up and down.  "
                                                         "Double-click a knob to reset it.  Click its name to type a value.");
    g.setColour (text.isNotEmpty() ? Theme::text : Theme::dimText);
    g.setFont (Theme::font (14.0f, text.isNotEmpty()));
    g.drawFittedText (shown, getLocalBounds().reduced (16, 2), juce::Justification::centredLeft, 1, 0.8f);
}
