#pragma once
// Vorlaeufige Oberflaeche (Etappe 2): vier Regler, Schalter und die Kurve zum Ansehen. Die Optik mit
// beigem Gehaeuse und die Korrektur von Hand kommen in Etappe 3.
#include "Plugin.h"

namespace rm
{
class Display final : public juce::Component
{
public:
    explicit Display (Processor& p) : processor (p) {}
    void paint (juce::Graphics&) override;

private:
    Processor& processor;
};

class Editor final : public juce::AudioProcessorEditor, private juce::AudioProcessorEditorARAExtension, private juce::Timer
{
public:
    explicit Editor (Processor&);
    ~Editor() override { stopTimer(); }

    void paint (juce::Graphics&) override;
    void resized() override;
    juce::AudioProcessorEditorARAExtension* getARAClientExtensions() override { return this; }

    /** Werte vom Modell in die Regler holen (Timer, Pruefprogramm). */
    void pull();

private:
    void timerCallback() override { pull(); }
    void push (bool finished);

    Processor& processor;
    Display display;
    juce::Slider target, strength, range, tempo;
    juce::ToggleButton autoTarget, active;
    juce::Label status;
    int seenRevision = -1;
    double seenPosition = -1.0;
    bool pulling = false;
};
} // namespace rm
