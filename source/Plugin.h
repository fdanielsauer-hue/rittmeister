#pragma once
#include "Model.h"

namespace rm
{
class Processor final : public juce::AudioProcessor, private juce::AudioProcessorARAExtension
{
public:
    Processor();

    void prepareToPlay (double, int) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    // Alles Gespeicherte liegt in den ARA-Daten des Projekts (Document).
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    juce::AudioProcessorARAExtension* getARAClientExtensions() override { return this; }

    /** Die Spur, auf der dieses Plugin sitzt. nullptr ohne ARA oder ohne Item. */
    Sequence* findTrack() const;
    Document* findDocument() const;

    // Fuer die Positionslinie
    std::atomic<double> playSeconds { 0.0 };
    std::atomic<bool> playing { false };
};
} // namespace rm
