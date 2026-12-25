#include "Plugin.h"
#include "Editor.h"

namespace rm
{
Processor::Processor()
    : juce::AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                             .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

void Processor::prepareToPlay (double rate, int block) { prepareToPlayForARA (rate, block, getMainBusNumOutputChannels(), getProcessingPrecision()); }
void Processor::releaseResources() { releaseResourcesForARA(); }

bool Processor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto out = l.getMainOutputChannelSet();
    return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo()) && l.getMainInputChannelSet() == out;
}

void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const juce::ScopedNoDenormals noDenormals;
    if (auto* head = getPlayHead())
        if (const auto p = head->getPosition())
        {
            playSeconds.store (p->getTimeInSeconds().orFallback (0.0), std::memory_order_relaxed);
            playing.store (p->getIsPlaying(), std::memory_order_relaxed);
        }
    // Ohne ARA laeuft der Ton unveraendert durch.
    processBlockForARA (buffer, isRealtime(), getPlayHead());
}

Document* Processor::findDocument() const
{
    return isBoundToARA() ? juce::ARADocumentControllerSpecialisation::getSpecialisedDocumentController<Document> (getDocumentController()) : nullptr;
}

Sequence* Processor::findTrack() const
{
    if (! isBoundToARA())
        return nullptr;
    // Reaper haengt die Spur an die Oberflaechen-Instanz. Item-FX kennen nur ihr eigenes Item.
    if (auto* e = getEditorRenderer<juce::ARAEditorRenderer>())
    {
        for (auto* s : e->getRegionSequences())
            return static_cast<Sequence*> (s);
        for (auto* r : e->getPlaybackRegions())
            return static_cast<Sequence*> (r->getRegionSequence());
    }
    if (auto* p = getPlaybackRenderer<juce::ARAPlaybackRenderer>())
        for (auto* r : p->getPlaybackRegions())
            return static_cast<Sequence*> (r->getRegionSequence());
    if (auto* v = getEditorView<juce::ARAEditorView>())
    {
        const auto& selection = v->getViewSelection();
        for (auto* s : selection.getRegionSequences<juce::ARARegionSequence>())
            return static_cast<Sequence*> (s);
        for (auto* r : selection.getPlaybackRegions<juce::ARAPlaybackRegion>())
            return static_cast<Sequence*> (r->getRegionSequence());
    }
    return nullptr;
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
} // namespace rm

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new rm::Processor(); }
