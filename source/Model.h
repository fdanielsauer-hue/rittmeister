#pragma once
// ARA-Seite: Projektmodell, Speichern und Laden, Tonausgabe.
//
//  Reaper legt je Spur eine Instanz fuer die Oberflaeche und je Item eine fuer den Ton an. Beide sehen
//  dasselbe Modell. Deshalb liegen alle Einstellungen hier und nicht in Plugin-Parametern.
//  Gespeichert wird je Bearbeitung (Audio Modification), denn Spuren kann ARA nicht speichern. Eine Spur
//  uebernimmt beim Laden die Einstellungen ihres ersten Items und gibt sie an neue Items weiter.
#include "Engine.h"
#include <map>
#include <optional>
#include <set>

namespace rm
{
class Source final : public juce::ARAAudioSource
{
public:
    using juce::ARAAudioSource::ARAAudioSource;
    ~Source() override { take->setReader (nullptr); }

    const std::shared_ptr<Take> take = std::make_shared<Take>();
    std::unique_ptr<juce::ARAAudioSourceReader> reader;
    bool changed = false; // Inhalt neu lesen, sobald der Host mit dem Umbau fertig ist
};

class Modification final : public juce::ARAAudioModification
{
public:
    Modification (juce::ARAAudioSource*, ARA::ARAAudioModificationHostRef, const juce::ARAAudioModification* toClone);

    const std::shared_ptr<Clip> clip;
    std::optional<Settings> settings; // leer = neu, noch keiner Spur zugeordnet
    std::vector<HandGain> hand;
};

class Sequence final : public juce::ARARegionSequence
{
public:
    using juce::ARARegionSequence::ARARegionSequence;

    std::optional<Settings> settings;
    const std::shared_ptr<TrackResult> result = std::make_shared<TrackResult>();
};

class Renderer;

class Document final : public juce::ARADocumentControllerSpecialisation
{
public:
    using juce::ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

    Engine engine;

    static Document& of (juce::ARARenderer&);

    /** Regler der ganzen Spur. finished: Ende der Bewegung, erst dann erfaehrt es der Host. */
    void setSettings (Sequence&, const Settings&, bool finished);
    /** Plan und Tonausgaben an das Modell anpassen. */
    void refresh();

    void addRenderer (Renderer* r) { renderers.insert (r); }
    void removeRenderer (Renderer* r) { renderers.erase (r); }

private:
    bool doRestoreObjectsFromStream (juce::ARAInputStream&, const juce::ARARestoreObjectsFilter*) override;
    bool doStoreObjectsToStream (juce::ARAOutputStream&, const juce::ARAStoreObjectsFilter*) override;

    juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() override;
    juce::ARARegionSequence* doCreateRegionSequence (juce::ARADocument*, ARA::ARARegionSequenceHostRef) override;
    juce::ARAAudioSource* doCreateAudioSource (juce::ARADocument*, ARA::ARAAudioSourceHostRef) override;
    juce::ARAAudioModification* doCreateAudioModification (juce::ARAAudioSource*, ARA::ARAAudioModificationHostRef,
                                                           const juce::ARAAudioModification*) override;

    void didEndEditing (juce::ARADocument*) override { refresh(); }
    void didEnableAudioSourceSamplesAccess (juce::ARAAudioSource*, bool enable) override;
    void doUpdateAudioSourceContent (juce::ARAAudioSource*, juce::ARAContentUpdateScopes) override;
    void didUpdateAudioSourceProperties (juce::ARAAudioSource*) override;
    void open (Source&);

    std::set<Renderer*> renderers;
};

/** Liest voraus, solange eine Aufnahme noch nicht im Speicher liegt. Ein Thread fuer alle Instanzen. */
struct StreamThread final : juce::TimeSliceThread
{
    StreamThread() : juce::TimeSliceThread ("Rittmeister Lesen") { startThread (Priority::high); }
};

/** Liest die Aufnahme, wendet die Kurve an und rechnet bei Bedarf die Abtastrate um. */
class Renderer final : public juce::ARAPlaybackRenderer
{
public:
    explicit Renderer (Document&);
    ~Renderer() override;

    void prepareToPlay (double, int, int, juce::AudioProcessor::ProcessingPrecision, AlwaysNonRealtime) override;
    void releaseResources() override;
    bool processBlock (juce::AudioBuffer<float>&, juce::AudioProcessor::Realtime, const juce::AudioPlayHead::PositionInfo&) noexcept override;
    using juce::ARAPlaybackRenderer::processBlock;

    /** Message-Thread: Items neu einlesen. */
    void rebuild();

private:
    void didAddPlaybackRegion (ARA::PlugIn::PlaybackRegion*) noexcept override { rebuild(); }
    void willRemovePlaybackRegion (ARA::PlugIn::PlaybackRegion*) noexcept override;

    struct Item
    {
        juce::Range<juce::int64> play;  // im Projekt, Samples der Projektrate
        double sourceStart, step;       // Stelle in der Aufnahme und Schritt je Projekt-Sample
        int channels;
        std::shared_ptr<Clip> clip;
        std::shared_ptr<const Curve> curve;
        std::shared_ptr<juce::BufferingAudioReader> stream; // bis die Aufnahme im Speicher liegt
        std::shared_ptr<const Take::Data> data;
    };
    struct Scene
    {
        std::vector<Item> items;
        juce::AudioBuffer<float> source, faded;
    };
    void build (const juce::ARAPlaybackRegion* without);
    bool readSource (Item&, juce::AudioBuffer<float>&, juce::int64 start, int n, bool realtime);
    bool render (Item&, Scene&, juce::AudioBuffer<float>& out, int offset, juce::int64 start, int n, bool realtime);

    Document& document;
    juce::SharedResourcePointer<StreamThread> streamThread;
    std::unique_ptr<Scene> scene;
    juce::SpinLock sceneLock;
    double sampleRate = 0.0;
    int blockSize = 0;
};
} // namespace rm
