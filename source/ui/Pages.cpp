#include "Pages.h"
#include "PresetBrowser.h"
#include "../PluginProcessor.h"

using namespace Params::ID;
using KS = Knob::Size;

//============================================================================== Play
PlayPage::PlayPage (UiContext& c) : Page (c)
{
    sounds = &panel ("Sounds", "click one to load it");
    browser = std::make_unique<PresetBrowser> (c);
    sounds->addAndMakeVisible (*browser);

    macros = &panel ("Macros", "four big knobs that change the whole sound");
    tone = &knob (*macros, macroTone, KS::big);
    motion = &knob (*macros, macroMotion, KS::big);
    space = &knob (*macros, macroSpace, KS::big);
    character = &knob (*macros, macroCharacter, KS::big);

    scopePanel = &panel ("Scope", "your sound, drawn");
    scope = std::make_unique<Scope> (c.processor);
    scopePanel->addAndMakeVisible (*scope);
    voicesLabel.setFont (Theme::font (12.0f, true));
    voicesLabel.setColour (juce::Label::textColourId, Theme::dimText);
    voicesLabel.setJustificationType (juce::Justification::centredRight);
    scopePanel->addAndMakeVisible (voicesLabel);

    quick = &panel ("Quick", "the settings you'll reach for most");
    modeCaption = &caption (*quick, "Play mode");
    mode = &segmented (*quick, voiceMode);
    octaveCaption = &caption (*quick, "Octave");
    octave = &segmented (*quick, oscOctave);
    chorusCaption = &caption (*quick, "Juno chorus");
    chorus = &segmented (*quick, chorusMode);
    glide = &knob (*quick, Params::ID::glide);
    arp = &make<Power> (*quick, c, arpOn, "Arpeggiator (see ARP)");

    startTimerHz (4);
}

PlayPage::~PlayPage() = default;

void PlayPage::timerCallback()
{
    const auto n = context.processor.getActiveVoices();
    voicesLabel.setText (juce::String (n) + (n == 1 ? " note playing" : " notes playing"), juce::dontSendNotification);
}

void PlayPage::resized()
{
    sounds->setBounds (0, 0, 360, 474);
    browser->setBounds (sounds->content());

    macros->setBounds (370, 0, 420, 290);
    // A 2 x 2 grid of big knobs, each with its explanation beside it
    const auto c = macros->content();
    const auto cellW = c.getWidth() / 2, cellH = c.getHeight() / 2;
    Knob* knobs[4] = { tone, motion, space, character };
    for (int i = 0; i < 4; ++i)
    {
        const auto cx = c.getX() + (i % 2) * cellW;
        const auto cy = c.getY() + (i / 2) * cellH;
        knobs[i]->setTopLeftPosition (cx + (cellW - knobs[i]->getWidth()) / 2, cy + (cellH - knobs[i]->getHeight()) / 2);
    }

    scopePanel->setBounds (800, 0, 260, 290);
    auto sc = scopePanel->content();
    voicesLabel.setBounds (sc.removeFromBottom (18));
    scope->setBounds (sc.withTrimmedBottom (4));

    quick->setBounds (370, 300, 690, 174);
    const auto q = quick->content();
    glide->setTopLeftPosition (q.getX(), q.getY() + 8);
    const auto left = q.getX() + glide->getWidth() + 14;
    modeCaption->setBounds (left + 4, q.getY() + 2, 200, 16);
    mode->setBounds (left, q.getY() + 20, 220, 30);
    octaveCaption->setBounds (left + 240, q.getY() + 2, 230, 16);
    octave->setBounds (left + 240, q.getY() + 20, 230, 30);
    chorusCaption->setBounds (left + 4, q.getY() + 62, 200, 16);
    chorus->setBounds (left, q.getY() + 80, 220, 30);
    arp->setBounds (left + 240, q.getY() + 83, 200, 24);
}

//============================================================================== Sound
SoundPage::SoundPage (UiContext& c) : Page (c)
{
    osc = &panel ("Oscillator", "where the sound starts");
    saw = &knob (*osc, sawLevel);
    pulse = &knob (*osc, pulseLevel);
    width = &knob (*osc, pulseWidth);
    pwm = &knob (*osc, pwmDepth);
    sub = &knob (*osc, subLevel);
    noise = &knob (*osc, noiseLevel);
    octaveCaption = &caption (*osc, "Octave");
    octave = &segmented (*osc, oscOctave);
    tune = &knob (*osc, oscTune, KS::small);

    stack = &panel ("Stack", "thicken it up");
    stackCaption = &caption (*stack, "Copies per note");
    stackVoices = &segmented (*stack, uniVoices);
    detune = &knob (*stack, uniDetune);
    spread = &knob (*stack, uniWidth);
    vintage = &knob (*stack, Params::ID::vintage);

    voice = &panel ("Voice", "how notes are played");
    modeCaption = &caption (*voice, "Play mode");
    mode = &segmented (*voice, voiceMode);
    glide = &knob (*voice, Params::ID::glide);
    modWheel = &knob (*voice, modWheelVib);
    bendCaption = &caption (*voice, "Bend range");
    bend = &make<Choice> (*voice, c, bendRange);

    filter = &panel ("Filter", "shapes the tone: dark to bright");
    typeCaption = &caption (*filter, "Type");
    filterType = &segmented (*filter, filterMode);
    cutoff = &knob (*filter, Params::ID::cutoff, KS::big);
    reso = &knob (*filter, resonance, KS::big);
    env = &knob (*filter, filterEnv);
    key = &knob (*filter, keyTrack);
    velocity = &knob (*filter, filterVel);
    drive = &knob (*filter, filterDrive);
    hpf = &knob (*filter, hpfCutoff);

    amp = &panel ("Amp Envelope", "how the volume moves over a note");
    envView = std::make_unique<EnvelopeView> (c.apvts, aAttack, aDecay, aSustain, aRelease);
    amp->addAndMakeVisible (*envView);
    attack = &knob (*amp, aAttack, KS::small);
    decay = &knob (*amp, aDecay, KS::small);
    sustain = &knob (*amp, aSustain, KS::small);
    release = &knob (*amp, aRelease, KS::small);
    ampVel = &knob (*amp, Params::ID::ampVel, KS::small);
}

void SoundPage::resized()
{
    osc->setBounds (0, 0, 470, 230);
    auto o = osc->content();
    int x = o.getX();
    for (auto* k : { saw, pulse, width, pwm, sub, noise })
    {
        k->setTopLeftPosition (x, o.getY());
        x += k->getWidth();
    }
    octaveCaption->setBounds (o.getX() + 4, o.getY() + 100, 200, 16);
    octave->setBounds (o.getX(), o.getY() + 118, 240, 30);
    tune->setTopLeftPosition (o.getX() + 270, o.getY() + 96);

    stack->setBounds (480, 0, 270, 230);
    auto s = stack->content();
    stackCaption->setBounds (s.getX() + 4, s.getY(), 200, 16);
    stackVoices->setBounds (s.getX(), s.getY() + 18, s.getWidth(), 30);
    x = s.getX() + (s.getWidth() - 3 * detune->getWidth()) / 2;
    for (auto* k : { detune, spread, vintage })
    {
        k->setTopLeftPosition (x, s.getY() + 64);
        x += k->getWidth();
    }

    voice->setBounds (760, 0, 300, 230);
    auto v = voice->content();
    modeCaption->setBounds (v.getX() + 4, v.getY(), 200, 16);
    mode->setBounds (v.getX(), v.getY() + 18, v.getWidth(), 30);
    glide->setTopLeftPosition (v.getX(), v.getY() + 64);
    modWheel->setTopLeftPosition (v.getX() + glide->getWidth() + 4, v.getY() + 64);
    bendCaption->setBounds (v.getX() + 170, v.getY() + 78, 100, 16);
    bend->setBounds (v.getX() + 170, v.getY() + 96, 100, 28);

    filter->setBounds (0, 240, 640, 234);
    auto f = filter->content();
    typeCaption->setBounds (f.getX() + 4, f.getY(), 200, 16);
    filterType->setBounds (f.getX(), f.getY() + 18, 400, 30);
    cutoff->setTopLeftPosition (f.getX(), f.getY() + 60);
    reso->setTopLeftPosition (f.getX() + cutoff->getWidth() + 4, f.getY() + 60);
    x = f.getX() + 2 * cutoff->getWidth() + 20;
    for (auto* k : { env, key, velocity, drive, hpf })
    {
        k->setTopLeftPosition (x, f.getY() + 80);
        x += k->getWidth();
    }

    amp->setBounds (650, 240, 410, 234);
    auto a = amp->content();
    envView->setBounds (a.getX(), a.getY() + 2, a.getWidth(), 92);
    x = a.getX() + (a.getWidth() - 5 * attack->getWidth()) / 2;
    for (auto* k : { attack, decay, sustain, release, ampVel })
    {
        k->setTopLeftPosition (x, a.getY() + 104);
        x += k->getWidth();
    }
}

//============================================================================== Move
MovePage::MovePage (UiContext& c) : Page (c)
{
    filterEnv = &panel ("Filter Envelope", "moves the filter over each note");
    envView = std::make_unique<EnvelopeView> (c.apvts, fAttack, fDecay, fSustain, fRelease);
    filterEnv->addAndMakeVisible (*envView);
    fA = &knob (*filterEnv, fAttack);
    fD = &knob (*filterEnv, fDecay);
    fS = &knob (*filterEnv, fSustain);
    fR = &knob (*filterEnv, fRelease);
    filterEnvNote = &make<Caption> (*filterEnv, "How much it moves the filter: the Env knob on the Sound page");

    pitchEnv = &panel ("Pitch Envelope", "bends the start of every note");
    pAmount = &knob (*pitchEnv, pEnvAmount, KS::big);
    pDecay = &knob (*pitchEnv, pEnvDecay, KS::big);
    pitchNote1 = &make<Caption> (*pitchEnv, "Small amounts add a click to basses and drums.");
    pitchNote2 = &make<Caption> (*pitchEnv, "Big ones make zaps, lasers and risers.");

    lfo = &panel ("LFO", "a slow wobble that moves other things");
    lfoView = std::make_unique<LfoView> (c.apvts);
    lfo->addAndMakeVisible (*lfoView);
    shapeCaption = &caption (*lfo, "Shape");
    shape = &make<Choice> (*lfo, c, lfoShape);
    sync = &make<Power> (*lfo, c, lfoSync, "Sync to tempo");
    retrig = &make<Power> (*lfo, c, lfoRetrig, "Restart on new phrase");
    rate = &knob (*lfo, lfoRate, KS::big);
    division = &knob (*lfo, lfoDivision, KS::big);
    delay = &knob (*lfo, lfoDelay, KS::big);
    goesCaption = &caption (*lfo, "Where it goes (Sound page: PWM)");
    vibrato = &knob (*lfo, lfoPitch, KS::big);
    lfoFilter = &knob (*lfo, Params::ID::lfoFilter, KS::big);
    tremolo = &knob (*lfo, lfoAmp, KS::big);

    startTimerHz (8);
    timerCallback();
}

void MovePage::timerCallback()
{
    // Show the rate in Hz, or in note lengths when the LFO is synced
    const auto synced = context.apvts.getRawParameterValue (lfoSync)->load() > 0.5f;
    if (synced != lastSync || ! rate->isVisible() == ! division->isVisible())
    {
        lastSync = synced;
        rate->setVisible (! synced);
        division->setVisible (synced);
    }
}

void MovePage::resized()
{
    filterEnv->setBounds (0, 0, 520, 230);
    auto f = filterEnv->content();
    envView->setBounds (f.getX(), f.getY() + 2, 200, f.getHeight() - 26);
    int x = f.getX() + 210;
    for (auto* k : { fA, fD, fS, fR })
    {
        k->setTopLeftPosition (x, f.getY() + 40);
        x += k->getWidth();
    }
    filterEnvNote->setBounds (f.getX(), f.getBottom() - 18, f.getWidth(), 16);

    pitchEnv->setBounds (530, 0, 530, 230);
    auto p = pitchEnv->content();
    pAmount->setTopLeftPosition (p.getX() + 10, p.getY() + 20);
    pDecay->setTopLeftPosition (p.getX() + 20 + pAmount->getWidth(), p.getY() + 20);
    pitchNote1->setBounds (p.getX() + 250, p.getY() + 50, 260, 18);
    pitchNote2->setBounds (p.getX() + 250, p.getY() + 72, 260, 18);

    lfo->setBounds (0, 240, 1060, 234);
    auto l = lfo->content();
    lfoView->setBounds (l.getX(), l.getY() + 2, 280, 78);
    shapeCaption->setBounds (l.getX() + 4, l.getY() + 86, 100, 16);
    shape->setBounds (l.getX(), l.getY() + 104, 180, 28);
    sync->setBounds (l.getX(), l.getY() + 140, 220, 22);
    retrig->setBounds (l.getX(), l.getY() + 166, 240, 22);

    x = l.getX() + 310;
    rate->setTopLeftPosition (x, l.getY() + 40);
    division->setTopLeftPosition (x, l.getY() + 40);
    delay->setTopLeftPosition (x + rate->getWidth() + 10, l.getY() + 40);

    x = l.getX() + 560;
    goesCaption->setBounds (x + 4, l.getY() + 10, 300, 16);
    for (auto* k : { vibrato, lfoFilter, tremolo })
    {
        k->setTopLeftPosition (x, l.getY() + 40);
        x += k->getWidth() + 12;
    }
}

//============================================================================== FX
FxPage::FxPage (UiContext& c) : Page (c)
{
    drive = &panel ("Drive");
    drive->setPower (std::make_unique<Power> (c, driveOn));
    driveAmount = &knob (*drive, Params::ID::driveAmount);
    driveTone = &knob (*drive, Params::ID::driveTone);

    phaser = &panel ("Phaser", "swoosh");
    phaser->setPower (std::make_unique<Power> (c, phaserOn));
    phRate = &knob (*phaser, phaserRate);
    phDepth = &knob (*phaser, phaserDepth);
    phFeedback = &knob (*phaser, phaserFeedback);
    phMix = &knob (*phaser, phaserMix);

    chorus = &panel ("Juno Chorus");
    chorusMode = &segmented (*chorus, Params::ID::chorusMode);
    chorusNote1 = &make<Caption> (*chorus, "I: gentle and wide.  II: deep.");
    chorusNote2 = &make<Caption> (*chorus, "I + II: a fast shimmer.");

    tape = &panel ("Tape", "old cassette");
    tape->setPower (std::make_unique<Power> (c, tapeOn));
    wow = &knob (*tape, tapeWow);
    flutter = &knob (*tape, tapeFlutter);
    age = &knob (*tape, tapeAge);

    delay = &panel ("Delay", "echoes in time");
    delay->setPower (std::make_unique<Power> (c, delayOn));
    delayTimeCaption = &caption (*delay, "Time");
    delayTime = &make<Choice> (*delay, c, Params::ID::delayTime);
    pingPong = &make<Power> (*delay, c, delayPingPong, "Ping-Pong");
    dFeedback = &knob (*delay, delayFeedback);
    dTone = &knob (*delay, delayTone);
    dMix = &knob (*delay, delayMix);

    reverb = &panel ("Reverb", "plate");
    reverb->setPower (std::make_unique<Power> (c, reverbOn));
    rSize = &knob (*reverb, reverbSize);
    rTone = &knob (*reverb, reverbTone);
    rPre = &knob (*reverb, reverbPreDelay);
    rMix = &knob (*reverb, reverbMix);

    pump = &panel ("Pump", "sidechain");
    pump->setPower (std::make_unique<Power> (c, pumpOn));
    pumpAmount = &knob (*pump, Params::ID::pumpAmount);
    pumpRateCaption = &caption (*pump, "Rate");
    pumpRate = &segmented (*pump, Params::ID::pumpRate);
}

void FxPage::resized()
{
    auto placeRow = [] (Panel& p, std::initializer_list<Knob*> knobs, int y) {
        const auto c = p.content();
        int total = 0;
        for (auto* k : knobs)
            total += k->getWidth();
        int x = c.getX() + (c.getWidth() - total) / 2;
        for (auto* k : knobs)
        {
            k->setTopLeftPosition (x, c.getY() + y);
            x += k->getWidth();
        }
    };

    drive->setBounds (0, 0, 196, 230);
    placeRow (*drive, { driveAmount, driveTone }, 40);

    phaser->setBounds (206, 0, 330, 230);
    placeRow (*phaser, { phRate, phDepth, phFeedback, phMix }, 40);

    chorus->setBounds (546, 0, 214, 230);
    auto ch = chorus->content();
    chorusMode->setBounds (ch.getX(), ch.getY() + 40, ch.getWidth(), 32);
    chorusNote1->setBounds (ch.getX(), ch.getY() + 90, ch.getWidth(), 18);
    chorusNote2->setBounds (ch.getX(), ch.getY() + 110, ch.getWidth(), 18);

    tape->setBounds (770, 0, 290, 230);
    placeRow (*tape, { wow, flutter, age }, 40);

    delay->setBounds (0, 240, 420, 234);
    auto d = delay->content();
    delayTimeCaption->setBounds (d.getX() + 4, d.getY() + 4, 100, 16);
    delayTime->setBounds (d.getX(), d.getY() + 22, 120, 28);
    pingPong->setBounds (d.getX() + 140, d.getY() + 25, 140, 22);
    placeRow (*delay, { dFeedback, dTone, dMix }, 76);

    reverb->setBounds (430, 240, 380, 234);
    placeRow (*reverb, { rSize, rTone, rPre, rMix }, 50);

    pump->setBounds (820, 240, 240, 234);
    auto pu = pump->content();
    pumpAmount->setTopLeftPosition (pu.getX() + (pu.getWidth() - pumpAmount->getWidth()) / 2, pu.getY() + 6);
    pumpRateCaption->setBounds (pu.getX() + 4, pu.getY() + 104, 100, 16);
    pumpRate->setBounds (pu.getX(), pu.getY() + 122, pu.getWidth(), 30);
}

//============================================================================== Arp
ArpPage::ArpPage (UiContext& c) : Page (c)
{
    arp = &panel ("Arpeggiator", "hold a chord and it plays the notes one by one, in time");
    on = &make<Power> (*arp, c, arpOn, "Arp on");
    hold = &make<Power> (*arp, c, arpHold, "Hold (keeps playing after you let go)");
    modeCaption = &caption (*arp, "Order");
    mode = &segmented (*arp, arpMode);
    rateCaption = &caption (*arp, "Speed");
    rate = &segmented (*arp, arpRate);
    octavesCaption = &caption (*arp, "Octaves");
    octaves = &segmented (*arp, arpOctaves);
    gate = &knob (*arp, arpGate, KS::big);
    swing = &knob (*arp, arpSwing, KS::big);

    now = &panel ("Now Playing");
    noteLabel.setJustificationType (juce::Justification::centred);
    noteLabel.setFont (Theme::font (64.0f, true));
    noteLabel.setColour (juce::Label::textColourId, Theme::gold);
    noteLabel.setText ("-", juce::dontSendNotification);
    now->addAndMakeVisible (noteLabel);
    tipLabel.setJustificationType (juce::Justification::topLeft);
    tipLabel.setMinimumHorizontalScale (1.0f);
    tipLabel.setFont (Theme::font (14.0f));
    tipLabel.setColour (juce::Label::textColourId, Theme::dimText);
    tipLabel.setText ("Try: switch the arp on, hold three notes, then turn up Octaves. "
                      "In Waveform, press play and the arp locks to the song's tempo. "
                      "With Hold on you can let go and play over the top.",
                      juce::dontSendNotification);
    now->addAndMakeVisible (tipLabel);

    startTimerHz (20);
}

void ArpPage::paint (juce::Graphics&) {}

void ArpPage::timerCallback()
{
    const auto n = context.processor.getArpNote();
    if (n != lastNote)
    {
        lastNote = n;
        noteLabel.setText (n >= 0 ? juce::MidiMessage::getMidiNoteName (n, true, true, 4) : juce::String ("-"),
                           juce::dontSendNotification);
    }
}

void ArpPage::resized()
{
    arp->setBounds (0, 0, 700, 474);
    auto a = arp->content();
    on->setBounds (a.getX(), a.getY() + 6, 140, 26);
    hold->setBounds (a.getX() + 160, a.getY() + 6, 360, 26);

    modeCaption->setBounds (a.getX() + 4, a.getY() + 50, 200, 16);
    mode->setBounds (a.getX(), a.getY() + 68, a.getWidth(), 34);
    rateCaption->setBounds (a.getX() + 4, a.getY() + 116, 200, 16);
    rate->setBounds (a.getX(), a.getY() + 134, a.getWidth(), 34);
    octavesCaption->setBounds (a.getX() + 4, a.getY() + 182, 200, 16);
    octaves->setBounds (a.getX(), a.getY() + 200, 300, 34);

    gate->setTopLeftPosition (a.getX() + 40, a.getY() + 270);
    swing->setTopLeftPosition (a.getX() + 200, a.getY() + 270);

    now->setBounds (710, 0, 350, 474);
    auto n = now->content();
    noteLabel.setBounds (n.removeFromTop (140));
    tipLabel.setBounds (n.removeFromTop (160).reduced (6, 10));
}
