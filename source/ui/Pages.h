#pragma once

#include "Controls.h"
#include "Views.h"

// The base for every page: owns its controls and has helpers for placing them
class Page : public juce::Component
{
public:
    explicit Page (UiContext& c) : context (c) {}

protected:
    template <typename T, typename... Args>
    T& make (juce::Component& parent, Args&&... args)
    {
        auto c = std::make_unique<T> (std::forward<Args> (args)...);
        auto& ref = *c;
        parent.addAndMakeVisible (ref);
        owned.push_back (std::move (c));
        return ref;
    }

    Panel& panel (const juce::String& title, const juce::String& subtitle = {}) { return make<Panel> (*this, title, subtitle); }
    Knob& knob (Panel& p, const juce::String& id, Knob::Size size = Knob::Size::normal, const juce::String& label = {})
    {
        return make<Knob> (p, context, id, size, label);
    }
    Segmented& segmented (Panel& p, const juce::String& id, juce::StringArray labels = {})
    {
        return make<Segmented> (p, context, id, std::move (labels));
    }
    Caption& caption (Panel& p, const juce::String& text) { return make<Caption> (p, text); }

    UiContext& context;
    std::vector<std::unique_ptr<juce::Component>> owned;
};

class PresetBrowser;

class PlayPage : public Page, private juce::Timer
{
public:
    explicit PlayPage (UiContext&);
    ~PlayPage() override;
    void resized() override;

private:
    void timerCallback() override;
    Panel *sounds, *macros, *scopePanel, *quick;
    std::unique_ptr<PresetBrowser> browser;
    Knob *tone, *motion, *space, *character, *glide;
    Segmented *mode, *octave, *chorus;
    Power* arp;
    Caption *modeCaption, *octaveCaption, *chorusCaption;
    std::unique_ptr<Scope> scope;
    juce::Label voicesLabel;
};

class SoundPage : public Page
{
public:
    explicit SoundPage (UiContext&);
    void resized() override;

private:
    Panel *osc, *stack, *voice, *filter, *amp;
    Knob *saw, *pulse, *width, *pwm, *sub, *noise, *tune;
    Segmented *octave, *stackVoices, *mode, *filterType;
    Caption *octaveCaption, *stackCaption, *modeCaption, *typeCaption, *bendCaption;
    Knob *detune, *spread, *vintage, *glide, *modWheel;
    Choice* bend;
    Knob *cutoff, *reso, *env, *key, *velocity, *drive, *hpf;
    Knob *attack, *decay, *sustain, *release, *ampVel;
    std::unique_ptr<EnvelopeView> envView;
};

class MovePage : public Page, private juce::Timer
{
public:
    explicit MovePage (UiContext&);
    void resized() override;

private:
    void timerCallback() override;
    Panel *filterEnv, *pitchEnv, *lfo;
    Knob *fA, *fD, *fS, *fR, *pAmount, *pDecay;
    Knob *rate, *division, *delay, *vibrato, *lfoFilter, *tremolo;
    Choice* shape;
    Power *sync, *retrig;
    Caption *shapeCaption, *goesCaption, *filterEnvNote, *pitchNote1, *pitchNote2;
    std::unique_ptr<EnvelopeView> envView;
    std::unique_ptr<LfoView> lfoView;
    bool lastSync = false;
};

class FxPage : public Page
{
public:
    explicit FxPage (UiContext&);
    void resized() override;

private:
    Panel *drive, *phaser, *chorus, *tape, *delay, *reverb, *pump;
    Knob *driveAmount, *driveTone;
    Knob *phRate, *phDepth, *phFeedback, *phMix;
    Segmented* chorusMode;
    Caption *chorusNote1, *chorusNote2;
    Knob *wow, *flutter, *age;
    Choice* delayTime;
    Caption *delayTimeCaption, *pumpRateCaption;
    Knob *dFeedback, *dTone, *dMix;
    Power* pingPong;
    Knob *rSize, *rTone, *rPre, *rMix;
    Knob* pumpAmount;
    Segmented* pumpRate;
};

class ArpPage : public Page, private juce::Timer
{
public:
    explicit ArpPage (UiContext&);
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    Panel *arp, *now;
    Power *on, *hold;
    Segmented *mode, *rate, *octaves;
    Caption *modeCaption, *rateCaption, *octavesCaption;
    Knob *gate, *swing;
    juce::Label noteLabel, tipLabel;
    int lastNote = -2;
};
