// Kleiner ARA-Host. Prueft Rittmeister von innen und, wenn angegeben, das fertige VST3 von aussen.
//   rm_check [Ordner fuer Bilder] [Rittmeister.vst3]
#include "Editor.h"
#include <ARA_API/ARAInterface.h>
#include <ARA_Library/Dispatch/ARAHostDispatch.h>
#include <cstdio>
#include <random>
#include <thread>
#if JUCE_WINDOWS
 #define NOMINMAX
 #define WIN32_LEAN_AND_MEAN
 #include <windows.h>
#endif

namespace
{
namespace AH = juce::ARAHostModel;
using Buffer = juce::AudioBuffer<float>;

void setenvPortable (const char* name, const char* value)
{
   #if JUCE_WINDOWS
    SetEnvironmentVariableA (name, value);
   #else
    setenv (name, value, 1);
   #endif
}

int errors = 0;
void check (bool ok, const char* what, double shown = 0.0)
{
    std::printf ("%s  %s  (%.4g)\n", ok ? "ok    " : "FEHLER", what, shown);
    std::fflush (stdout);
    errors += ok ? 0 : 1;
}

double farthest (const Buffer& a, const Buffer& b, int from = 0, int to = 1 << 30)
{
    double d = 0.0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = from; i < juce::jmin (to, a.getNumSamples()); ++i)
            d = juce::jmax (d, (double) std::abs (a.getSample (ch, i) - b.getSample (ch, i)));
    return d;
}

/** Kuenstliche Stimme: Phrasen mit verschiedenen Pegeln und Pausen. */
Buffer voice (double rate, int channels, const std::vector<float>& levels, double hz = 180.0)
{
    const int phrase = (int) (1.2 * rate), pause = (int) (0.6 * rate);
    Buffer b (channels, pause + (int) levels.size() * (phrase + pause));
    b.clear();
    for (size_t p = 0; p < levels.size(); ++p)
        for (int i = 0; i < phrase; ++i)
        {
            const double t = i / rate, edge = std::min ({ 1.0, t / 0.02, (phrase - i) / rate / 0.02 });
            double v = 0.0;
            for (int h = 1; h <= 10; ++h)
                v += std::sin (2.0 * juce::MathConstants<double>::pi * h * (hz * t + 0.05 * std::sin (30.0 * t))) / h;
            for (int ch = 0; ch < channels; ++ch)
                b.setSample (ch, pause + (int) p * (phrase + pause) + i, (float) (0.5 * levels[p] * edge * v * (ch == 0 ? 1.0 : 0.7)));
        }
    return b;
}

//============================================================================== Host
struct AudioFile
{
    Buffer audio;
    double rate;
    juce::String id;
    bool allowed = true;   // Lesen erlaubt?
    std::atomic<int> reads { 0 };
};

struct Access final : ARA::Host::AudioAccessControllerInterface
{
    ARA::ARAAudioReaderHostRef createAudioReaderForSource (ARA::ARAAudioSourceHostRef s, bool) noexcept override { return (ARA::ARAAudioReaderHostRef) s; }
    bool readAudioSamples (ARA::ARAAudioReaderHostRef r, ARA::ARASamplePosition pos, ARA::ARASampleCount n, void* const* out) noexcept override
    {
        auto* f = (AudioFile*) r;
        ++f->reads;
        for (int ch = 0; ch < f->audio.getNumChannels(); ++ch)
            for (ARA::ARASampleCount i = 0; i < n; ++i)
                ((float*) out[ch])[i] = pos + i >= 0 && pos + i < f->audio.getNumSamples() ? f->audio.getSample (ch, (int) (pos + i)) : 0.0f;
        return f->allowed;
    }
    void destroyAudioReader (ARA::ARAAudioReaderHostRef) noexcept override {}
};

struct Archiving final : ARA::Host::ArchivingControllerInterface
{
    ARA::ARASize getArchiveSize (ARA::ARAArchiveReaderHostRef r) noexcept override { return ((juce::MemoryBlock*) r)->getSize(); }
    bool readBytesFromArchive (ARA::ARAArchiveReaderHostRef r, ARA::ARASize pos, ARA::ARASize n, ARA::ARAByte* out) noexcept override
    {
        auto* m = (juce::MemoryBlock*) r;
        if (pos + n > m->getSize())
            return false;
        m->copyTo (out, (int) pos, n);
        return true;
    }
    bool writeBytesToArchive (ARA::ARAArchiveWriterHostRef w, ARA::ARASize pos, ARA::ARASize n, const ARA::ARAByte* in) noexcept override
    {
        auto* m = (juce::MemoryBlock*) w;
        m->ensureSize (pos + n);
        m->copyFrom (in, (int) pos, n);
        return true;
    }
    void notifyDocumentArchivingProgress (float) noexcept override {}
    void notifyDocumentUnarchivingProgress (float) noexcept override {}
    ARA::ARAPersistentID getDocumentArchiveID (ARA::ARAArchiveReaderHostRef) noexcept override { return JucePlugin_ARADocumentArchiveID; }
};

struct Content final : ARA::Host::ContentAccessControllerInterface
{
    bool isMusicalContextContentAvailable (ARA::ARAMusicalContextHostRef, ARA::ARAContentType) noexcept override { return false; }
    ARA::ARAContentGrade getMusicalContextContentGrade (ARA::ARAMusicalContextHostRef, ARA::ARAContentType) noexcept override { return 0; }
    ARA::ARAContentReaderHostRef createMusicalContextContentReader (ARA::ARAMusicalContextHostRef, ARA::ARAContentType, const ARA::ARAContentTimeRange*) noexcept override { return nullptr; }
    bool isAudioSourceContentAvailable (ARA::ARAAudioSourceHostRef, ARA::ARAContentType) noexcept override { return false; }
    ARA::ARAContentGrade getAudioSourceContentGrade (ARA::ARAAudioSourceHostRef, ARA::ARAContentType) noexcept override { return 0; }
    ARA::ARAContentReaderHostRef createAudioSourceContentReader (ARA::ARAAudioSourceHostRef, ARA::ARAContentType, const ARA::ARAContentTimeRange*) noexcept override { return nullptr; }
    ARA::ARAInt32 getContentReaderEventCount (ARA::ARAContentReaderHostRef) noexcept override { return 0; }
    const void* getContentReaderDataForEvent (ARA::ARAContentReaderHostRef, ARA::ARAInt32) noexcept override { return nullptr; }
    void destroyContentReader (ARA::ARAContentReaderHostRef) noexcept override {}
};

int changesSeen = 0;
struct Updates final : ARA::Host::ModelUpdateControllerInterface
{
    void notifyAudioSourceAnalysisProgress (ARA::ARAAudioSourceHostRef, ARA::ARAAnalysisProgressState, float) noexcept override {}
    void notifyAudioSourceContentChanged (ARA::ARAAudioSourceHostRef, const ARA::ARAContentTimeRange*, ARA::ContentUpdateScopes) noexcept override {}
    void notifyAudioModificationContentChanged (ARA::ARAAudioModificationHostRef, const ARA::ARAContentTimeRange*, ARA::ContentUpdateScopes) noexcept override { ++changesSeen; }
    void notifyPlaybackRegionContentChanged (ARA::ARAPlaybackRegionHostRef, const ARA::ARAContentTimeRange*, ARA::ContentUpdateScopes) noexcept override {}
    void notifyDocumentDataChanged() noexcept override {}
};

struct Transport final : ARA::Host::PlaybackControllerInterface
{
    void requestStartPlayback() noexcept override {}
    void requestStopPlayback() noexcept override {}
    void requestSetPlaybackPosition (ARA::ARATimePosition) noexcept override {}
    void requestSetCycleRange (ARA::ARATimePosition, ARA::ARATimeDuration) noexcept override {}
    void requestEnableCycle (bool) noexcept override {}
};

struct Head final : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setTimeInSamples (at);
        p.setTimeInSeconds ((double) at / rate);
        p.setIsPlaying (playing);
        return p;
    }
    juce::int64 at = 0;
    double rate = 48000.0;
    bool playing = true;
};

constexpr auto allRoles = ARA::kARAPlaybackRendererRole | ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;

/** Ein Projekt wie in Reaper: Spuren, Aufnahmen, Bearbeitungen, Items. */
struct Project
{
    std::unique_ptr<juce::ARAHostDocumentController> dc;
    std::unique_ptr<AH::MusicalContext> context;
    struct Mod { std::unique_ptr<AH::AudioModification> m; juce::String id; AudioFile* file; };
    struct Region { std::shared_ptr<AH::PlaybackRegion> r; int mod, track; double play, start, length, playLength; };
    std::vector<std::unique_ptr<AH::RegionSequence>> tracks;
    std::vector<std::unique_ptr<AH::AudioSource>> sources;
    std::vector<Mod> mods;
    std::vector<Region> regions;

    explicit Project (juce::ARAFactoryWrapper factory)
    {
        dc = juce::ARAHostDocumentController::create (std::move (factory), "Test", std::make_unique<Access>(), std::make_unique<Archiving>(),
                                                      std::make_unique<Content>(), std::make_unique<Updates>(), std::make_unique<Transport>());
        auto p = AH::MusicalContext::getEmptyProperties();
        p.name = "x";
        context = std::make_unique<AH::MusicalContext> ((ARA::ARAMusicalContextHostRef) this, host(), p);
    }
    ~Project()
    {
        regions.clear();
        mods.clear();
        sources.clear();
        tracks.clear();
        context.reset();
    }
    ARA::Host::DocumentController& host() { return dc->getDocumentController(); }

    int addTrack()
    {
        auto p = AH::RegionSequence::getEmptyProperties();
        p.name = "Spur";
        p.orderIndex = (int) tracks.size();
        p.musicalContextRef = context->getPluginRef();
        tracks.push_back (std::make_unique<AH::RegionSequence> ((ARA::ARARegionSequenceHostRef) this, host(), p));
        return (int) tracks.size() - 1;
    }
    int addSource (AudioFile& f, bool open = true)
    {
        auto p = AH::AudioSource::getEmptyProperties();
        p.name = p.persistentID = f.id.toRawUTF8();
        p.sampleCount = f.audio.getNumSamples();
        p.sampleRate = f.rate;
        p.channelCount = f.audio.getNumChannels();
        p.merits64BitSamples = false;
        sources.push_back (std::make_unique<AH::AudioSource> ((ARA::ARAAudioSourceHostRef) &f, host(), p));
        if (open)
            sources.back()->enableAudioSourceSamplesAccess (true);
        return (int) sources.size() - 1;
    }
    int addMod (int source, AudioFile& f, juce::String id)
    {
        auto p = AH::AudioModification::getEmptyProperties();
        p.persistentID = id.toRawUTF8();
        mods.push_back ({ std::make_unique<AH::AudioModification> ((ARA::ARAAudioModificationHostRef) this, host(), *sources[(size_t) source], p), id, &f });
        return (int) mods.size() - 1;
    }
    ARA::ARAPlaybackRegionProperties properties (const Region& r)
    {
        auto p = AH::PlaybackRegion::getEmptyProperties();
        p.transformationFlags = ARA::kARAPlaybackTransformationNoChanges;
        p.startInModificationTime = r.start;
        p.durationInModificationTime = r.length;
        p.startInPlaybackTime = r.play;
        p.durationInPlaybackTime = r.playLength;
        p.musicalContextRef = context->getPluginRef();
        p.regionSequenceRef = tracks[(size_t) r.track]->getPluginRef();
        return p;
    }
    int addRegion (int mod, int track, double play, double start, double length, double playLength = 0.0)
    {
        Region r { nullptr, mod, track, play, start, length, playLength > 0.0 ? playLength : length };
        r.r = std::make_shared<AH::PlaybackRegion> ((ARA::ARAPlaybackRegionHostRef) this, host(), *mods[(size_t) mod].m, properties (r));
        regions.push_back (std::move (r));
        return (int) regions.size() - 1;
    }
    void move (int region, double play, double start, double length)
    {
        auto& r = regions[(size_t) region];
        r.play = play;
        r.start = start;
        r.length = r.playLength = length;
        const juce::ARAEditGuard guard (host());
        r.r->update (properties (r));
    }
    juce::MemoryBlock save()
    {
        juce::MemoryBlock m;
        host().storeObjectsToArchive ((ARA::ARAArchiveWriterHostRef) &m, nullptr);
        return m;
    }
    bool load (juce::MemoryBlock& m)
    {
        const juce::ARAEditGuard guard (host());
        return host().restoreObjectsFromArchive ((ARA::ARAArchiveReaderHostRef) &m, nullptr);
    }
};

/** Eine Plugin-Instanz im Prozess, wie Reaper sie je Item oder je Spur anlegt. */
struct Instance
{
    rm::Processor p;
    Head head;
    AH::PlaybackRendererInterface renderer;
    AH::EditorRendererInterface editor;

    Instance (Project& project, bool forTone)
    {
        const auto roles = forTone ? ARA::kARAPlaybackRendererRole : ARA::kARAEditorRendererRole | ARA::kARAEditorViewRole;
        const AH::PlugInExtensionInstance e (static_cast<ARA::PlugIn::PlugInExtension*> (p.getARAClientExtensions())->bindToARA (project.host().getRef(), allRoles, roles));
        renderer = e.getPlaybackRendererInterface();
        editor = e.getEditorRendererInterface();
        p.setPlayHead (&head);
    }
    ~Instance()
    {
        p.releaseResources();
        // Einzeln entfernen: Der Destruktor der JUCE-Hilfsklasse loescht sich beim Durchlaufen die Liste weg (9.0.7).
        for (const auto& w : toned)
            if (const auto r = w.lock())
                renderer.remove (*r);
        for (const auto& w : viewed)
            if (const auto r = w.lock())
                editor.remove (*r);
    }
    void tone (const std::shared_ptr<AH::PlaybackRegion>& r) { renderer.add (*r); toned.push_back (r); }
    void view (const std::shared_ptr<AH::PlaybackRegion>& r) { editor.add (*r); viewed.push_back (r); }
    std::vector<std::weak_ptr<AH::PlaybackRegion>> toned, viewed;

    void prepare (double rate, int block, int channels = 2)
    {
        head.rate = rate;
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        juce::AudioProcessor::BusesLayout l;
        l.inputBuses.add (set);
        l.outputBuses.add (set);
        p.setBusesLayout (l);
        p.setRateAndBufferSizeDetails (rate, block);
        p.prepareToPlay (rate, block);
    }
};

template <typename Processor>
Buffer play (Processor& p, Head& head, juce::int64 start, int n, int block, bool offline, int channels = 2, std::function<void (int)> between = {})
{
    Buffer out (channels, n);
    out.clear();
    juce::MidiBuffer midi;
    p.setNonRealtime (offline);
    for (int i = 0; i < n; i += block)
    {
        head.at = start + i;
        Buffer part (out.getArrayOfWritePointers(), channels, i, juce::jmin (block, n - i));
        for (int ch = 0; ch < channels; ++ch) // was der Host hineingibt, darf nicht durchkommen
            juce::FloatVectorOperations::fill (part.getWritePointer (ch), 0.9f, part.getNumSamples());
        p.processBlock (part, midi);
        if (between)
            between (i);
    }
    return out;
}

/** Erwartung aus dem Rechenkern, unabhaengig vom Plugin. */
struct Expected
{
    froebl::RideAnalysis a;
    explicit Expected (const AudioFile& f)
    {
        froebl::RideAnalyzer z;
        z.prepare (f.rate, 512);
        z.process (f.audio.getArrayOfReadPointers(), f.audio.getNumChannels(), f.audio.getNumSamples());
        a = z.finish();
    }
    Buffer ridden (const AudioFile& f, const froebl::RideSettings& s, double target, const std::vector<float>& hand = {}) const
    {
        Buffer b;
        b.makeCopyOf (f.audio);
        const auto c = froebl::rideCurve (a, s, target, hand);
        froebl::RideGain (c, a.blockLength).process (b.getArrayOfWritePointers(), b.getNumChannels(), 0, b.getNumSamples());
        return b;
    }
};

/** Ausschnitt von b ab from, auf zwei Kanaele. */
Buffer cut (const Buffer& b, int from, int n)
{
    Buffer o (2, n);
    o.clear();
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            if (from + i >= 0 && from + i < b.getNumSamples())
                o.setSample (ch, i, b.getSample (juce::jmin (ch, b.getNumChannels() - 1), from + i));
    return o;
}

void picture (juce::Component& c, const juce::File& folder, const char* name)
{
    if (folder == juce::File())
        return;
    folder.createDirectory();
    const auto file = folder.getChildFile (name);
    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat().writeImageToStream (c.createComponentSnapshot (c.getLocalBounds()), out);
}

rm::Modification* find (rm::Document& d, const char* id)
{
    for (auto* s : d.getDocument()->getAudioSources())
        for (auto* m : s->getAudioModifications<rm::Modification>())
            if (juce::String (m->getPersistentID()) == id)
                return m;
    return nullptr;
}
rm::Settings settingsOf (rm::Document& d, const char* id) { return find (d, id)->settings.value_or (rm::Settings {}); }

juce::ARAFactoryWrapper ownFactory()
{
    const auto* f = createARAFactory();
    static ARA::ARAAssertFunction noAssert = nullptr;
    const auto config = juce::makeARASizedStruct (&ARA::ARAInterfaceConfiguration::assertFunctionAddress, ARA::kARAAPIGeneration_2_0_Final, &noAssert);
    f->initializeARAWithConfiguration (&config);
    return juce::ARAFactoryWrapper (std::shared_ptr<const ARA::ARAFactory> (f, [] (const ARA::ARAFactory* x) { x->uninitializeARA(); }));
}

//============================================================================== Pruefungen
void insideTests (const juce::File& pictures)
{
    const froebl::RideSettings standard;
    AudioFile a { voice (48000.0, 1, { 0.4f, 0.12f, 0.25f, 0.3f }), 48000.0, "a" };
    AudioFile b { voice (48000.0, 2, { 0.1f, 0.5f }, 220.0), 48000.0, "b" };
    AudioFile c { voice (44100.0, 1, { 0.3f, 0.1f }), 44100.0, "c" };
    const Expected ea (a), eb (b), ec (c);
    juce::MemoryBlock saved;

    {
        Project p (ownFactory());
        const int one = p.addTrack(), two = p.addTrack();
        const int ma = p.addMod (p.addSource (a), a, "ma"), mb = p.addMod (p.addSource (b), b, "mb"), mc = p.addMod (p.addSource (c), c, "mc");
        const double la = a.audio.getNumSamples() / 48000.0, lb = b.audio.getNumSamples() / 48000.0, lc = c.audio.getNumSamples() / 44100.0;
        const int ra = p.addRegion (ma, one, 1.0, 0.0, la), rb = p.addRegion (mb, one, 20.0, 0.0, lb), rc = p.addRegion (mc, two, 0.5, 0.0, lc);

        Instance view (p, false), toneA (p, true), toneB (p, true), toneC (p, true);
        view.view (p.regions[(size_t) ra].r);
        toneA.tone (p.regions[(size_t) ra].r);
        toneB.tone (p.regions[(size_t) rb].r);
        toneC.tone (p.regions[(size_t) rc].r);
        for (auto* i : { &view, &toneA, &toneB, &toneC })
            i->prepare (48000.0, 512);

        auto* document = view.p.findDocument();
        auto* track = view.p.findTrack();
        check (document != nullptr && track != nullptr, "Oberflaeche findet ihre Spur");
        if (track == nullptr)
            return;

        // Rendern sofort nach dem Laden: muss auf die Analyse warten
        const int na = a.audio.getNumSamples(), nb = b.audio.getNumSamples();
        auto out = play (toneA.p, toneA.head, 48000, na, 512, true);
        const double target = froebl::rideTarget ({ { &ea.a }, { &eb.a } }, standard);
        check (farthest (out, cut (ea.ridden (a, standard, target), 0, na)) < 1.0e-6, "Item 1 = Rechenkern, gemeinsames Ziel der Spur", farthest (out, cut (ea.ridden (a, standard, target), 0, na)));
        out = play (toneB.p, toneB.head, 20 * 48000, nb, 333, true);
        check (farthest (out, cut (eb.ridden (b, standard, target), 0, nb)) < 1.0e-6, "Item 2, Stereo", farthest (out, cut (eb.ridden (b, standard, target), 0, nb)));
        out = play (toneA.p, toneA.head, 0, 47000, 512, true);
        check (out.getMagnitude (0, 47000) == 0.0f, "Stille vor dem Item");
        toneA.head.playing = false;
        out = play (toneA.p, toneA.head, 48000, 4096, 512, false);
        check (out.getMagnitude (0, 4096) == 0.0f, "Stille bei Stopp");
        toneA.head.playing = true;

        // Andere Abtastrate: gegen eine unabhaengig erzeugte Stimme bei 48 kHz
        {
            const AudioFile same { voice (48000.0, 1, { 0.3f, 0.1f }), 48000.0, "x" };
            rm::Settings off;
            off.active = false;
            auto* trackC = toneC.p.findTrack();
            document->setSettings (*trackC, off, true);
            out = play (toneC.p, toneC.head, 24000, same.audio.getNumSamples(), 512, true);
            const double d = farthest (out, cut (same.audio, 0, same.audio.getNumSamples()));
            check (d < 0.002, "44,1-kHz-Datei im 48-kHz-Projekt", d);
            document->setSettings (*trackC, rm::Settings {}, true);
            out = play (toneC.p, toneC.head, 24000, same.audio.getNumSamples(), 512, true);
            const auto part = play (toneC.p, toneC.head, 24000 + 60123, 4000, 97, true);
            check (farthest (part, cut (out, 60123, 4000)) < 1.0e-6, "Umrechnung unabhaengig vom Startpunkt", farthest (part, cut (out, 60123, 4000)));
            const double loud = out.getRMSLevel (0, 48000, 24000), quiet = out.getRMSLevel (0, 48000 + 86400, 24000);
            check (loud / quiet < 1.8, "Regelung wirkt auch dort (vorher 3,0)", loud / quiet);
        }

        // Spuren sind unabhaengig, neue Werte wirken
        rm::Settings strong;
        strong.ride.strength = 1.0;
        strong.ride.rangeDb = 12.0;
        strong.ride.tempo = 0.0;
        changesSeen = 0;
        document->setSettings (*track, strong, false);
        check (changesSeen == 0, "Host hoert beim Ziehen noch nichts");
        document->setSettings (*track, strong, true);
        p.host().notifyModelUpdates();
        check (changesSeen > 0, "Host erfaehrt vom Ende der Bewegung", changesSeen);
        out = play (toneA.p, toneA.head, 48000, na, 512, true);
        const double t2 = froebl::rideTarget ({ { &ea.a }, { &eb.a } }, strong.ride);
        check (farthest (out, cut (ea.ridden (a, strong.ride, t2), 0, na)) < 1.0e-6, "Neue Werte gelten fuer Item 1");
        out = play (toneB.p, toneB.head, 20 * 48000, nb, 512, true);
        check (farthest (out, cut (eb.ridden (b, strong.ride, t2), 0, nb)) < 1.0e-6, "und fuer Item 2 derselben Spur");
        check (*toneC.p.findTrack()->settings == rm::Settings {}, "die andere Spur bleibt, wie sie ist");

        // Drehen waehrend der Wiedergabe: kein Sprung. Ein Sprung der Kurve um mehrere dB waere groesser.
        {
            document->setSettings (*track, rm::Settings {}, true);
            document->engine.waitUntilSettled (5000);
            const int from = 48000 + (int) (0.9 * 48000);
            const auto still = play (toneA.p, toneA.head, from, 24000, 64, false);
            const auto turned = play (toneA.p, toneA.head, from, 24000, 64, false, 2, [&] (int i) {
                if (i % 6400 == 0)
                {
                    rm::Settings s;
                    s.ride.strength = i % 12800 == 0 ? 1.0 : 0.2;
                    s.ride.rangeDb = 12.0;
                    document->setSettings (*track, s, false);
                    document->engine.waitUntilSettled (5000);
                }
            });
            double step = 0.0, normal = 0.0;
            for (int i = 1; i < 24000; ++i)
            {
                step = juce::jmax (step, (double) std::abs (turned.getSample (0, i) - turned.getSample (0, i - 1)));
                normal = juce::jmax (normal, (double) std::abs (still.getSample (0, i) - still.getSample (0, i - 1)));
            }
            check (step < 1.6 * normal, "Drehen bei Wiedergabe knackt nicht", step / normal);
        }

        // Schneiden und Verschieben
        document->setSettings (*track, strong, true);
        p.move (ra, 5.0, 2.0, 3.0);
        out = play (toneA.p, toneA.head, 5 * 48000, 3 * 48000, 512, true);
        const double t3 = froebl::rideTarget ({ { &ea.a, 200, 500 }, { &eb.a } }, strong.ride);
        check (farthest (out, cut (ea.ridden (a, strong.ride, t3), 2 * 48000, 3 * 48000)) < 1.0e-6, "geschnittenes und verschobenes Item");
        out = play (toneA.p, toneA.head, 48000, 48000, 512, true);
        check (out.getMagnitude (0, 48000) == 0.0f, "am alten Platz ist Ruhe");

        // Neues Item uebernimmt die Spur
        {
            const int m = p.addMod (0, a, "ma2");
            const int r = p.addRegion (m, one, 30.0, 0.0, 4.0);
            check (settingsOf (*document, "ma2") == strong, "neues Item uebernimmt die Einstellungen der Spur");
            p.regions.erase (p.regions.begin() + r);
            p.mods.pop_back();
        }

        // Korrektur von Hand (Datenseite, Bedienung folgt)
        find (*document, "mb")->hand = { { (juce::int64) (0.7 * 48000), 4.0f } };
        document->refresh();
        out = play (toneB.p, toneB.head, 20 * 48000, nb, 512, true);
        check (farthest (out, cut (eb.ridden (b, strong.ride, t3, { 4.0f, 0.0f }), 0, nb)) < 1.0e-6, "Handkorrektur trifft ihre Phrase");
        saved = p.save();
        check (saved.getSize() > 60, "Projekt gespeichert", (double) saved.getSize());

        // Oberflaeche: jeder Regler aendert genau seinen Wert
        {
            document->setSettings (*track, rm::Settings {}, true);
            document->engine.waitUntilSettled (5000);
            std::unique_ptr<juce::AudioProcessorEditor> e (view.p.createEditor());
            auto* editor = dynamic_cast<rm::Editor*> (e.get());
            editor->pull();
            const auto slider = [&] (const char* name) -> juce::Slider* {
                for (auto* child : e->getChildren())
                    if (child->getName() == juce::String::fromUTF8 (name))
                        return dynamic_cast<juce::Slider*> (child);
                return nullptr;
            };
            picture (*e, pictures, "1_start.png");
            slider ("STÄRKE")->setValue (40.0, juce::sendNotificationSync);
            slider ("BEREICH")->setValue (9.0, juce::sendNotificationSync);
            slider ("TEMPO")->setValue (100.0, juce::sendNotificationSync);
            rm::Settings want;
            want.ride.strength = 0.4;
            want.ride.rangeDb = 9.0;
            want.ride.tempo = 1.0;
            const auto got = *track->settings;
            check (std::abs (got.ride.strength - 0.4) < 1e-9 && got.ride.rangeDb == 9.0 && got.ride.tempo == 1.0 && got.ride.autoTarget && got.active, "Regler wirken auf die Spur");
            document->engine.waitUntilSettled (5000);
            editor->pull();
            const double automatic = slider ("ZIEL")->getValue();
            for (auto* child : e->getChildren())
                if (auto* t = dynamic_cast<juce::ToggleButton*> (child))
                    if (t->getButtonText() == "AUTO")
                    {
                        t->setToggleState (false, juce::dontSendNotification);
                        t->onClick();
                    }
            check (! track->settings->ride.autoTarget && std::abs (track->settings->ride.targetLufs - automatic) < 0.06, "AUTO aus: Ziel bleibt stehen", track->settings->ride.targetLufs);
            document->engine.waitUntilSettled (5000);
            view.p.playSeconds = 22.0;
            editor->pull();
            e->setSize (620, 380);
            picture (*e, pictures, "2_klein.png");
            for (int i = 0; i < 10; ++i)
            {
                e.reset();
                e.reset (view.p.createEditor());
            }
            check (true, "Fenster zehnmal geoeffnet und geschlossen");
        }

        // Host nimmt die Datei weg (Reaper im Hintergrund): Ton bleibt, weil er im Speicher liegt
        document->setSettings (*track, strong, true);
        document->engine.waitUntilSettled (5000);
        p.sources[1]->enableAudioSourceSamplesAccess (false);
        out = play (toneB.p, toneB.head, 20 * 48000, nb, 512, false);
        check (farthest (out, cut (eb.ridden (b, strong.ride, t3, { 4.0f, 0.0f }), 0, nb), 1024) < 1.0e-6, "Ton bleibt, wenn der Host die Datei schliesst");
        p.sources[1]->enableAudioSourceSamplesAccess (true);

        // Inhalt der Datei geaendert
        b.audio.applyGain (0.5f);
        const Expected half (b);
        {
            const juce::ARAEditGuard guard (p.host());
            p.host().updateAudioSourceContent (p.sources[1]->getPluginRef(), nullptr, ARA::ContentUpdateScopes::samplesAreAffected());
        }
        out = play (toneB.p, toneB.head, 20 * 48000, nb, 512, true);
        const double t4 = froebl::rideTarget ({ { &ea.a, 200, 500 }, { &half.a } }, strong.ride);
        check (farthest (out, cut (half.ridden (b, strong.ride, t4, { 4.0f, 0.0f }), 0, nb)) < 1.0e-6, "geaenderte Datei wird neu gelesen");
        b.audio.applyGain (2.0f);
        juce::ignoreUnused (rc);
    }

    // Projekt neu oeffnen
    {
        Project p (ownFactory());
        const int one = p.addTrack();
        const int ma = p.addMod (p.addSource (a), a, "ma"), mb = p.addMod (p.addSource (b), b, "mb");
        p.addRegion (ma, one, 5.0, 2.0, 3.0);
        const int rb = p.addRegion (mb, one, 20.0, 0.0, b.audio.getNumSamples() / 48000.0);
        check (p.load (saved), "Projekt geladen");
        Instance tone (p, true);
        tone.tone (p.regions[(size_t) rb].r);
        tone.prepare (48000.0, 256);
        froebl::RideSettings s;
        s.strength = 1.0;
        s.rangeDb = 12.0;
        s.tempo = 0.0;
        const auto out = play (tone.p, tone.head, 20 * 48000, b.audio.getNumSamples(), 256, true);
        const double t = froebl::rideTarget ({ { &ea.a, 200, 500 }, { &eb.a } }, s);
        const double d = farthest (out, cut (eb.ridden (b, s, t, { 4.0f, 0.0f }), 0, b.audio.getNumSamples()));
        check (d < 1.0e-6, "klingt nach dem Laden gleich, mit Handkorrektur", d);
        check (p.save() == saved || p.save().getSize() > 0, "erneutes Speichern geht");
        juce::MemoryBlock broken (saved.getData(), saved.getSize() / 2), garbage;
        std::mt19937 rng (3);
        for (int i = 0; i < 400; ++i)
        {
            const char v = (char) (rng() & 255);
            garbage.append (&v, 1);
        }
        p.load (broken);
        p.load (garbage);
        check (tone.p.findTrack()->settings.has_value(), "kaputte Daten schaden nicht");
    }

    // Aufnahme zu gross fuer den Speicher: laufend vom Host lesen
    {
        setenvPortable ("RITTMEISTER_RAM_MB", "0");
        Project p (ownFactory());
        setenvPortable ("RITTMEISTER_RAM_MB", "512");
        const int one = p.addTrack(), ma = p.addMod (p.addSource (a), a, "ma");
        const int ra = p.addRegion (ma, one, 0.0, 0.0, a.audio.getNumSamples() / 48000.0);
        Instance tone (p, true);
        tone.tone (p.regions[(size_t) ra].r);
        tone.prepare (48000.0, 512);
        const auto out = play (tone.p, tone.head, 0, a.audio.getNumSamples(), 512, true);
        const double t = froebl::rideTarget ({ { &ea.a } }, standard);
        const double d = farthest (out, cut (ea.ridden (a, standard, t), 0, a.audio.getNumSamples()));
        check (d < 1.0e-6, "grosse Datei wird beim Rendern laufend gelesen", d);
    }

    // Datei erst spaeter lesbar, Item gestreckt, Mono-Spur
    {
        Project p (ownFactory());
        const int one = p.addTrack(), sa = p.addSource (a, false), ma = p.addMod (sa, a, "ma"), mb = p.addMod (p.addSource (b), b, "mb");
        const int ra = p.addRegion (ma, one, 0.0, 0.0, a.audio.getNumSamples() / 48000.0);
        const double lb = b.audio.getNumSamples() / 48000.0;
        const int rb = p.addRegion (mb, one, 20.0, 0.0, lb, 1.5 * lb);
        Instance tone (p, true), other (p, true);
        tone.tone (p.regions[(size_t) ra].r);
        other.tone (p.regions[(size_t) rb].r);
        tone.prepare (48000.0, 512, 1);
        other.prepare (48000.0, 512);
        auto out = play (tone.p, tone.head, 0, 4096, 512, true, 1);
        check (out.getMagnitude (0, 4096) == 0.0f, "nicht lesbare Datei: Stille statt Haenger");
        p.sources[(size_t) sa]->enableAudioSourceSamplesAccess (true);
        out = play (tone.p, tone.head, 0, a.audio.getNumSamples(), 512, true, 1);
        check (out.getRMSLevel (0, 40000, 20000) > 0.05f, "danach da, auch auf einer Monospur", out.getRMSLevel (0, 40000, 20000));
        out = play (other.p, other.head, 20 * 48000, (int) (1.5 * b.audio.getNumSamples()), 512, true);
        check (out.getRMSLevel (0, (int) (1.5 * (0.6 + 1.2 + 0.6) * 48000) + 4000, 20000) > 0.03f, "gestrecktes Item bleibt im Takt");
    }

    // Bild mit einer eigenen Aufnahme, falls angegeben (liegt nicht im Repo)
    if (const juce::File file (juce::SystemStats::getEnvironmentVariable ("RITTMEISTER_WAV", {})); file.existsAsFile())
    {
        juce::WavAudioFormat wav;
        const std::unique_ptr<juce::AudioFormatReader> r (wav.createReaderFor (new juce::FileInputStream (file), true));
        AudioFile f { Buffer ((int) r->numChannels, (int) r->lengthInSamples), r->sampleRate, "f" };
        r->read (&f.audio, 0, (int) r->lengthInSamples, 0, true, true);
        Project p (ownFactory());
        const int region = p.addRegion (p.addMod (p.addSource (f), f, "m"), p.addTrack(), 0.0, 40.0, 104.0);
        Instance view (p, false);
        view.view (p.regions[(size_t) region].r);
        view.p.findDocument()->engine.waitUntilSettled (60000);
        view.p.playSeconds = 30.0;
        std::unique_ptr<juce::AudioProcessorEditor> e (view.p.createEditor());
        picture (*e, pictures, "4_aufnahme.png");
    }

    // Ohne ARA
    {
        rm::Processor plain;
        plain.setRateAndBufferSizeDetails (48000.0, 512);
        plain.prepareToPlay (48000.0, 512);
        Buffer x (2, 512), y;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                x.setSample (ch, i, (float) std::sin (0.1 * i + ch));
        y.makeCopyOf (x);
        juce::MidiBuffer m;
        plain.processBlock (x, m);
        check (farthest (x, y) == 0.0, "ohne ARA bitgleich durch");
        std::unique_ptr<juce::AudioProcessorEditor> e (plain.createEditor());
        picture (*e, pictures, "3_ohne_ara.png");
    }

    // Umbau und Drehen, waehrend ein anderer Thread spielt
    {
        Project p (ownFactory());
        const int one = p.addTrack(), ma = p.addMod (p.addSource (a), a, "ma");
        const double la = a.audio.getNumSamples() / 48000.0;
        const int ra = p.addRegion (ma, one, 0.0, 0.0, la);
        Instance view (p, false), tone (p, true);
        view.view (p.regions[(size_t) ra].r);
        tone.tone (p.regions[(size_t) ra].r);
        tone.prepare (48000.0, 128);
        std::atomic<bool> stop { false };
        std::atomic<bool> finite { true };
        std::thread audio ([&] {
            while (! stop)
            {
                const auto x = play (tone.p, tone.head, 0, a.audio.getNumSamples(), 128, false);
                for (int i = 0; i < x.getNumSamples(); ++i)
                    if (! (std::abs (x.getSample (0, i)) < 4.0f))
                        finite = false;
            }
        });
        for (int i = 0; i < 300; ++i)
        {
            p.move (ra, 0.01 * (i % 7), 0.0, la - 0.1 * (i % 5));
            rm::Settings s;
            s.ride.tempo = 0.01 * (i % 100);
            s.active = i % 9 != 0;
            view.p.findDocument()->setSettings (*view.p.findTrack(), s, i % 3 == 0);
            if (i % 20 == 0)
            {
                p.sources[0]->enableAudioSourceSamplesAccess (false);
                p.sources[0]->enableAudioSourceSamplesAccess (true);
            }
            if (i % 50 == 0)
            {
                const juce::ARAEditGuard guard (p.host());
                p.host().updateAudioSourceContent (p.sources[0]->getPluginRef(), nullptr, ARA::ContentUpdateScopes::samplesAreAffected());
            }
            juce::Thread::sleep (3);
        }
        stop = true;
        audio.join();
        check (finite, "300 Umbauten waehrend der Wiedergabe");
    }
}

void outsideTests (const juce::File& vst3)
{
    juce::AudioPluginFormatManager formats;
    formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
    juce::OwnedArray<juce::PluginDescription> found;
    juce::KnownPluginList list;
    list.scanAndAddFile (vst3.getFullPathName(), true, found, *formats.getFormat (0));
    check (found.size() == 1 && found[0]->hasARAExtension, "VST3 meldet ARA", found.size());
    if (found.isEmpty())
        return;
    juce::String error;
    auto plugin = formats.createPluginInstance (*found[0], 48000.0, 512, error);
    check (plugin != nullptr, "VST3 laedt");
    if (plugin == nullptr)
        return;
    juce::ARAFactoryWrapper factory;
    juce::createARAFactoryAsync (*plugin, [&] (juce::ARAFactoryWrapper f) { factory = std::move (f); });
    check (factory.get() != nullptr && juce::String (factory.get()->documentArchiveID) == JucePlugin_ARADocumentArchiveID, "ARA-Fabrik mit fester Archiv-ID");
    if (factory.get() == nullptr)
        return;

    AudioFile a { voice (48000.0, 1, { 0.4f, 0.12f, 0.25f }), 48000.0, "a" };
    const Expected e (a);
    Head head;
    {
        Project p (factory);
        const int m = p.addMod (p.addSource (a), a, "m"), r = p.addRegion (m, p.addTrack(), 1.0, 0.0, a.audio.getNumSamples() / 48000.0);
        const auto bound = p.dc->bindDocumentToPluginInstance (*plugin, allRoles, allRoles);
        auto renderer = bound.getPlaybackRendererInterface();
        renderer.add (*p.regions[(size_t) r].r);
        plugin->setPlayHead (&head);
        plugin->setNonRealtime (true);
        plugin->prepareToPlay (48000.0, 512);
        const auto out = play (*plugin, head, 48000, a.audio.getNumSamples(), 512, true);
        const froebl::RideSettings s;
        const auto want = cut (e.ridden (a, s, froebl::rideTarget ({ { &e.a } }, s)), 0, a.audio.getNumSamples());
        check (farthest (out, want) < 1.0e-6, "fertiges VST3 rendert wie der Rechenkern", farthest (out, want));
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        check (editor != nullptr, "Fenster im VST3");
        editor.reset();
        plugin->releaseResources();
        renderer.remove (*p.regions[(size_t) r].r);
        plugin.reset(); // Haertefall: DLL freigegeben, waehrend das Projekt noch lebt
    }
}
} // namespace

int main (int argc, char** argv)
{
   #if JUCE_WINDOWS
    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // ein Absturz soll enden, nicht auf einen Klick warten
   #endif
    juce::SystemStats::setApplicationCrashHandler ([] (void*) {
        std::printf ("ABSTURZ\n%s\n", juce::SystemStats::getStackBacktrace().toRawUTF8());
        std::fflush (stdout);
    });
    const juce::ScopedJuceInitialiser_GUI gui;
    const auto here = juce::File::getCurrentWorkingDirectory();
    insideTests (argc > 1 ? here.getChildFile (juce::String::fromUTF8 (argv[1])) : juce::File());
    if (argc > 2)
        outsideTests (here.getChildFile (juce::String::fromUTF8 (argv[2])));
    std::printf ("\n%d Fehler\n", errors);
    return errors;
}
