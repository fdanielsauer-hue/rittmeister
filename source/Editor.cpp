#include "Editor.h"

namespace rm
{
namespace
{
juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }

const juce::Colour caseColour { 0xffd9cfb8 }, ink { 0xff2a2620 }, screen { 0xff1d1413 }, wave { 0xff2f6d68 },
    line { 0xffff8a3c }, soft { 0xffe9dccb };

juce::String decimal (double v, int places) { return juce::String (v, places).replaceCharacter ('.', ',').replace ("-", u8 ("−")); }
} // namespace

void Display::paint (juce::Graphics& g)
{
    g.fillAll (screen);
    const auto area = getLocalBounds().toFloat();
    g.setFont (juce::FontOptions (15.0f));
    auto* track = processor.findTrack();
    if (track == nullptr || track->getPlaybackRegions().empty())
    {
        g.setColour (soft);
        g.drawFittedText (processor.findDocument() == nullptr
                              ? u8 ("Kein ARA. In Reaper unter Einstellungen, Plug-ins, ARA einschalten und Rittmeister als erstes Plugin auf die Spur legen.")
                              : u8 ("Auf dieser Spur liegt noch keine Aufnahme."),
                          getLocalBounds().reduced (24), juce::Justification::centred, 3);
        return;
    }

    double from = 1.0e12, to = 0.0;
    for (auto* r : track->getPlaybackRegions())
    {
        from = juce::jmin (from, r->getStartInPlaybackTime());
        to = juce::jmax (to, r->getEndInPlaybackTime());
    }
    const float width = area.getWidth() - 44.0f, middle = area.getCentreY(), dB = area.getHeight() / 28.0f;
    const double perPixel = juce::jmax (1.0e-6, (to - from) / width);

    for (int d : { -12, -6, 0, 6, 12 })
    {
        g.setColour (soft.withAlpha (0.2f));
        g.fillRect (0.0f, middle - (float) d * dB, width, 1.0f);
        g.setColour (soft);
        g.setFont (juce::FontOptions (13.0f));
        g.drawText ((d > 0 ? "+" : "") + decimal (d, 0) + (d == 0 ? " dB" : ""), juce::Rectangle<float> (width + 6.0f, middle - (float) d * dB - 9.0f, 38.0f, 18.0f),
                    juce::Justification::centredLeft);
    }
    for (auto* r : track->getPlaybackRegions())
    {
        const auto* m = r->getAudioModification<Modification>();
        const auto data = m->clip->take->getData();
        const auto curve = m->clip->getCurve();
        const float x0 = (float) ((r->getStartInPlaybackTime() - from) / perPixel), x1 = (float) ((r->getEndInPlaybackTime() - from) / perPixel);
        g.setColour (soft.withAlpha (0.06f));
        g.fillRect (x0, 0.0f, x1 - x0, area.getHeight());
        if (data == nullptr)
            continue;
        const double speed = r->getDurationInAudioModificationTime() / juce::jmax (1.0e-9, r->getDurationInPlaybackTime());
        const auto blockAt = [&] (float x) { return (int) (100.0 * (r->getStartInAudioModificationTime() + (x - x0) * perPixel * speed)); };
        juce::Path path;
        bool started = false;
        g.setColour (wave);
        for (float x = std::ceil (x0); x < x1; x += 1.0f)
        {
            const int a = juce::jmax (0, blockAt (x)), b = juce::jmax (a + 1, blockAt (x + 1.0f));
            float peak = 0.0f, gain = 0.0f;
            for (int k = a; k < b && k < (int) data->peaks.size(); ++k)
                peak = juce::jmax (peak, data->peaks[(size_t) k]);
            if (curve != nullptr && ! curve->db.empty())
                gain = curve->db[(size_t) juce::jmin (a, (int) curve->db.size() - 1)];
            const float h = juce::jmin (0.5f, 0.5f * std::sqrt (peak * juce::Decibels::decibelsToGain (gain))) * area.getHeight();
            g.fillRect (x, middle - h, 1.0f, 2.0f * h);
            const float y = middle - gain * dB;
            if (started)
                path.lineTo (x, y);
            else
                path.startNewSubPath (x, y);
            started = true;
        }
        g.setColour (line);
        g.strokePath (path, juce::PathStrokeType (2.0f));
    }
    const auto play = (float) ((processor.playSeconds.load() - from) / perPixel);
    if (play >= 0.0f && play <= width)
    {
        g.setColour (juce::Colours::white);
        g.fillRect (play, 0.0f, 1.5f, area.getHeight());
    }
}

Editor::Editor (Processor& p)
    : juce::AudioProcessorEditor (&p), juce::AudioProcessorEditorARAExtension (&p), processor (p), display (p)
{
    addAndMakeVisible (display);
    const auto setup = [this] (juce::Slider& s, const char* name, double low, double high, double step) {
        addAndMakeVisible (s);
        s.setName (u8 (name));
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 100, 22);
        s.setRange (low, high, step);
        s.setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (0xffb83a27));
        s.setColour (juce::Slider::rotarySliderOutlineColourId, ink.withAlpha (0.35f));
        s.setColour (juce::Slider::thumbColourId, ink);
        s.setColour (juce::Slider::textBoxTextColourId, ink);
        s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s.onValueChange = [this] { push (false); };
        s.onDragEnd = [this] { push (true); };
    };
    const Settings start;
    setup (target, "ZIEL", -36.0, -12.0, 0.1);
    setup (strength, "STÄRKE", 0.0, 100.0, 1.0);
    setup (range, "BEREICH", 0.0, 12.0, 0.1);
    setup (tempo, "TEMPO", 0.0, 100.0, 1.0);
    target.textFromValueFunction = [] (double v) { return decimal (v, 1) + " LUFS"; };
    strength.textFromValueFunction = [] (double v) { return decimal (v, 0) + " %"; };
    range.textFromValueFunction = [] (double v) { return u8 ("±") + decimal (v, 1) + " dB"; };
    tempo.textFromValueFunction = [] (double v) {
        return juce::String (v < 1.0 ? "Phrase" : v < 45.0 ? "Phrase / Wort" : v <= 55.0 ? "Wort" : v < 99.0 ? "Wort / Silbe" : "Silbe");
    };
    const auto number = [] (const juce::String& t) { return t.replaceCharacter (',', '.').replace (u8 ("−"), "-").retainCharacters ("0123456789.-").getDoubleValue(); };
    for (auto* s : { &target, &strength, &range })
        s->valueFromTextFunction = number;
    tempo.valueFromTextFunction = [number] (const juce::String& t) {
        return t.startsWithIgnoreCase ("P") ? 0.0 : t.startsWithIgnoreCase ("W") ? 50.0 : t.startsWithIgnoreCase ("S") ? 100.0 : number (t);
    };
    strength.setDoubleClickReturnValue (true, 100.0 * start.ride.strength);
    range.setDoubleClickReturnValue (true, start.ride.rangeDb);
    tempo.setDoubleClickReturnValue (true, 100.0 * start.ride.tempo);
    for (auto* s : { &target, &strength, &range, &tempo })
        s->updateText();
    for (auto* b : { &autoTarget, &active })
    {
        addAndMakeVisible (*b);
        b->setColour (juce::ToggleButton::textColourId, ink);
        b->setColour (juce::ToggleButton::tickColourId, ink);
        b->setColour (juce::ToggleButton::tickDisabledColourId, ink);
        b->onClick = [this] { push (true); };
    }
    autoTarget.setButtonText ("AUTO");
    active.setButtonText ("REGELUNG AN");
    addAndMakeVisible (status);
    status.setColour (juce::Label::textColourId, ink);
    status.setJustificationType (juce::Justification::centredRight);

    setResizable (true, false); // verlangt ARA
    setResizeLimits (620, 380, 2000, 1200);
    setSize (900, 480);
    pull();
    startTimerHz (20);
}

void Editor::push (bool finished)
{
    if (pulling)
        return;
    auto* document = processor.findDocument();
    auto* track = processor.findTrack();
    if (document == nullptr || track == nullptr)
        return;
    Settings s;
    s.active = active.getToggleState();
    s.ride.autoTarget = autoTarget.getToggleState();
    s.ride.targetLufs = target.getValue();
    s.ride.strength = 0.01 * strength.getValue();
    s.ride.rangeDb = range.getValue();
    s.ride.tempo = 0.01 * tempo.getValue();
    document->setSettings (*track, s, finished);
}

void Editor::pull()
{
    auto* document = processor.findDocument();
    auto* track = processor.findTrack();
    const auto s = track != nullptr ? track->settings.value_or (Settings {}) : Settings {};
    const bool measured = track != nullptr && track->result->ready.load();
    {
        const juce::ScopedValueSetter<bool> guard (pulling, true);
        for (auto* c : std::initializer_list<juce::Component*> { &strength, &range, &tempo, &autoTarget, &active })
            c->setEnabled (track != nullptr);
        target.setEnabled (track != nullptr && ! s.ride.autoTarget);
        active.setToggleState (s.active, juce::dontSendNotification);
        autoTarget.setToggleState (s.ride.autoTarget, juce::dontSendNotification);
        const auto show = [] (juce::Slider& slider, double v) {
            if (! slider.isMouseButtonDown())
                slider.setValue (v, juce::dontSendNotification);
        };
        // AUTO zeigt das berechnete Ziel. Schaltet man AUTO aus, bleibt es dort stehen.
        show (target, s.ride.autoTarget && measured ? (double) track->result->targetLufs.load() : s.ride.targetLufs);
        show (strength, 100.0 * s.ride.strength);
        show (range, s.ride.rangeDb);
        show (tempo, 100.0 * s.ride.tempo);
    }

    juce::String text;
    if (track != nullptr)
    {
        int phrases = 0;
        bool waiting = false, stretched = false;
        for (auto* r : track->getPlaybackRegions())
        {
            const auto data = r->getAudioModification<Modification>()->clip->take->getData();
            waiting = waiting || data == nullptr;
            stretched = stretched || std::abs (r->getDurationInAudioModificationTime() / juce::jmax (1.0e-9, r->getDurationInPlaybackTime()) - 1.0) > 1.0e-6;
            if (data != nullptr)
                for (const auto& p : data->analysis.phrases)
                    phrases += 0.01 * p.last >= r->getStartInAudioModificationTime() && 0.01 * p.first <= r->getEndInAudioModificationTime();
        }
        text = waiting ? (document->engine.isSettled() ? u8 ("Aufnahme nicht lesbar") : u8 ("Analyse läuft …"))
                       : juce::String (phrases) + (phrases == 1 ? " Phrase" : " Phrasen");
        if (stretched)
            text += u8 (" · gestrecktes Item, bitte vorher rendern");
    }
    status.setText (text, juce::dontSendNotification);

    const int revision = document != nullptr ? document->engine.getRevision() : 0;
    const double position = processor.playSeconds.load();
    if (revision != seenRevision || position != seenPosition || track == nullptr)
    {
        seenRevision = revision;
        seenPosition = position;
        display.repaint();
    }
}

void Editor::paint (juce::Graphics& g)
{
    g.fillAll (caseColour);
    g.setColour (ink);
    g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    g.drawText ("RITTMEISTER", 20, 10, 220, 30, juce::Justification::centredLeft);
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    for (auto* s : { &target, &strength, &range, &tempo })
        g.drawText (s->getName(), s->getBounds().withHeight (20).translated (0, -20), juce::Justification::centred);
}

void Editor::resized()
{
    auto area = getLocalBounds().reduced (20, 10);
    auto head = area.removeFromTop (30);
    head.removeFromLeft (200);
    active.setBounds (head.removeFromRight (150));
    status.setBounds (head);
    area.removeFromTop (8);
    auto controls = area.removeFromBottom (150);
    display.setBounds (area);
    controls.removeFromTop (28);
    const int w = (controls.getWidth() - 80) / 4;
    for (auto* s : { &target, &strength, &range, &tempo })
    {
        s->setBounds (controls.removeFromLeft (w).withSizeKeepingCentre (juce::jmin (w, 130), controls.getHeight()));
        if (s == &target)
            autoTarget.setBounds (controls.removeFromLeft (80).withSizeKeepingCentre (76, 26));
    }
}
} // namespace rm
