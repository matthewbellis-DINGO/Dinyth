#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// Every colour and size in one place, so the look can be changed in one go.
// The "psychedelic sunset": deep purple night, with orange, pink and gold like the sun going down.
namespace Theme
{
    // Background
    inline const juce::Colour nightTop { 0xff140a2a };
    inline const juce::Colour nightBottom { 0xff2b0f3e };

    // Panels
    inline const juce::Colour panel { 0xd91e1036 };
    inline const juce::Colour panelEdge { 0xff3d2160 };
    inline const juce::Colour panelTitle { 0xffffb36b };

    // The sunset
    inline const juce::Colour gold { 0xffffc857 };
    inline const juce::Colour orange { 0xffff8a3d };
    inline const juce::Colour pink { 0xffff4f8b };
    inline const juce::Colour magenta { 0xffc13584 };
    inline const juce::Colour violet { 0xff9b5de5 };

    // Text
    inline const juce::Colour text { 0xffffeedd };
    inline const juce::Colour dimText { 0xffb9a4cc };

    // Controls
    inline const juce::Colour knobBody { 0xff2c1847 };
    inline const juce::Colour knobBodyDark { 0xff170b28 };
    inline const juce::Colour track { 0xff3a2456 };
    inline const juce::Colour off { 0xff4a3366 };

    inline constexpr int designWidth = 1100;
    inline constexpr int designHeight = 720;

    inline juce::Font font (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
    }

    // The sunset gradient, from gold at one point to purple at the other
    inline juce::ColourGradient sunset (juce::Point<float> from, juce::Point<float> to)
    {
        juce::ColourGradient g (gold, from, violet, to, false);
        g.addColour (0.35, orange);
        g.addColour (0.65, pink);
        return g;
    }
}
