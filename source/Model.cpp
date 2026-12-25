#include "Model.h"
#include "Resample.h"

namespace rm
{
namespace
{
constexpr int archiveVersion = 1;

Source& sourceOf (juce::ARAAudioSource* s) { return *static_cast<Source*> (s); }

std::vector<juce::ARAPlaybackRegion*> inOrder (const juce::ARARegionSequence& s)
{
    auto regions = s.getPlaybackRegions();
    std::stable_sort (regions.begin(), regions.end(), [] (auto* a, auto* b) { return a->getStartInPlaybackTime() < b->getStartInPlaybackTime(); });
    return regions;
}
} // namespace

Modification::Modification (juce::ARAAudioSource* source, ARA::ARAAudioModificationHostRef ref, const juce::ARAAudioModification* toClone)
    : juce::ARAAudioModification (source, ref, toClone), clip (std::make_shared<Clip> (sourceOf (source).take))
{
    if (const auto* other = static_cast<const Modification*> (toClone))
    {
        settings = other->settings;
        hand = other->hand;
    }
}

//==============================================================================
juce::ARAPlaybackRenderer* Document::doCreatePlaybackRenderer() { return new Renderer (*this); }

juce::ARARegionSequence* Document::doCreateRegionSequence (juce::ARADocument* d, ARA::ARARegionSequenceHostRef ref)
{
    return new Sequence (d, ref);
}

juce::ARAAudioSource* Document::doCreateAudioSource (juce::ARADocument* d, ARA::ARAAudioSourceHostRef ref)
{
    return new Source (d, ref);
}

juce::ARAAudioModification* Document::doCreateAudioModification (juce::ARAAudioSource* s, ARA::ARAAudioModificationHostRef ref,
                                                                 const juce::ARAAudioModification* toClone)
{
    return new Modification (s, ref, toClone);
}

void Document::open (Source& s)
{
    s.take->setReader (nullptr);
    s.reader.reset();
    if (std::exchange (s.changed, false))
        s.take->forget();
    if (s.isSampleAccessEnabled())
    {
        s.reader = std::make_unique<juce::ARAAudioSourceReader> (&s);
        s.take->setReader (s.reader.get());
    }
    engine.wake();
}

void Document::didEnableAudioSourceSamplesAccess (juce::ARAAudioSource* s, bool) 
{
    open (sourceOf (s));
    for (auto* r : renderers)
        r->rebuild(); // der Vorausleser hat waehrend der Sperre Stille gelesen
}

void Document::doUpdateAudioSourceContent (juce::ARAAudioSource* s, juce::ARAContentUpdateScopes scopes)
{
    // Noch nicht oeffnen: JUCE macht in dieser Meldung alle Leser ungueltig, auch einen gerade neu angelegten.
    if (scopes.affectSamples())
        sourceOf (s).changed = true;
}

void Document::didUpdateAudioSourceProperties (juce::ARAAudioSource* s)
{
    // Meist aendert sich nur der Name. Die Laenge entscheidet, ob neu gelesen werden muss.
    auto& source = sourceOf (s);
    const auto data = source.take->getData();
    const bool readerLost = source.reader != nullptr && ! source.reader->isValid();
    if (readerLost || (data != nullptr
        && (data->analysis.numSamples != s->getSampleCount() || data->analysis.sampleRate != s->getSampleRate())))
        source.changed = true;
}

void Document::setSettings (Sequence& s, const Settings& next, bool finished)
{
    s.settings = next;
    refresh();
    if (! finished)
        return;
    for (auto* region : s.getPlaybackRegions())
    {
        region->getAudioModification()->notifyContentChanged (juce::ARAContentUpdateScopes::samplesAreAffected(), true);
        region->notifyContentChanged (juce::ARAContentUpdateScopes::samplesAreAffected(), true);
    }
}

void Document::refresh()
{
    for (auto* s : getDocument()->getAudioSources())
        if (sourceOf (s).changed)
            open (sourceOf (s));

    std::vector<TrackPlan> plan;
    for (auto* rs : getDocument()->getRegionSequences())
    {
        auto& track = *static_cast<Sequence*> (rs);
        const auto regions = inOrder (track);
        if (regions.empty())
            continue;
        for (auto* r : regions)
            if (! track.settings)
                track.settings = r->getAudioModification<Modification>()->settings;
        if (! track.settings)
            track.settings = Settings {};

        TrackPlan t { *track.settings, {}, track.result };
        for (auto* r : regions)
        {
            auto* m = r->getAudioModification<Modification>();
            m->settings = track.settings;
            t.parts.push_back ({ m->clip, m->hand, r->getStartInAudioModificationTime(), r->getEndInAudioModificationTime() });
        }
        plan.push_back (std::move (t));
    }
    engine.setPlan (std::move (plan));
    for (auto* r : renderers)
        r->rebuild();
}

//==============================================================================
bool Document::doStoreObjectsToStream (juce::ARAOutputStream& out, const juce::ARAStoreObjectsFilter* filter)
{
    const auto& all = filter->getAudioModificationsToStore<Modification>();
    bool ok = out.writeInt (archiveVersion) && out.writeInt ((int) all.size());
    for (const auto* m : all)
    {
        // Ein Block je Bearbeitung mit Laenge: Aeltere Fassungen koennen Unbekanntes ueberspringen.
        juce::MemoryOutputStream block;
        const auto s = m->settings.value_or (Settings {});
        block.writeBool (s.active);
        block.writeBool (s.ride.autoTarget);
        block.writeDouble (s.ride.targetLufs);
        block.writeDouble (s.ride.strength);
        block.writeDouble (s.ride.rangeDb);
        block.writeDouble (s.ride.tempo);
        block.writeInt ((int) m->hand.size());
        for (const auto& h : m->hand)
        {
            block.writeInt64 (h.sample);
            block.writeFloat (h.db);
        }
        ok = ok && out.writeString (juce::String::fromUTF8 (m->getPersistentID().c_str())) && out.writeInt ((int) block.getDataSize())
                && out.write (block.getData(), block.getDataSize());
    }
    return ok;
}

bool Document::doRestoreObjectsFromStream (juce::ARAInputStream& in, const juce::ARARestoreObjectsFilter* filter)
{
    if (in.readInt() < 1)
        return false;
    const int count = in.readInt();
    std::set<const Modification*> restored;
    for (int i = 0; i < count && ! in.failed(); ++i)
    {
        const auto id = in.readString();
        const int size = in.readInt();
        if (size < 0 || size > (1 << 24))
            return false;
        juce::MemoryBlock raw ((size_t) size);
        if (in.read (raw.getData(), size) != size)
            return false;
        auto* m = filter->getAudioModificationToRestoreStateWithID<Modification> (id.toRawUTF8());
        if (m == nullptr)
            continue;

        juce::MemoryInputStream block (raw, false);
        const auto number = [&block] (double low, double high, double fallback) {
            const double v = block.readDouble();
            return std::isfinite (v) ? juce::jlimit (low, high, v) : fallback;
        };
        Settings s;
        s.active = block.readBool();
        s.ride.autoTarget = block.readBool();
        s.ride.targetLufs = number (-60.0, 0.0, s.ride.targetLufs);
        s.ride.strength = number (0.0, 1.0, s.ride.strength);
        s.ride.rangeDb = number (0.0, 12.0, s.ride.rangeDb);
        s.ride.tempo = number (0.0, 1.0, s.ride.tempo);
        m->settings = s;
        m->hand.clear();
        for (int n = juce::jlimit (0, 100000, block.readInt()); n > 0 && ! block.isExhausted(); --n)
        {
            const auto sample = block.readInt64();
            const float db = block.readFloat();
            if (std::isfinite (db))
                m->hand.push_back ({ sample, juce::jlimit (-24.0f, 24.0f, db) });
        }
        restored.insert (m);
    }
    // Kommt eine ganze Spur zurueck (Projekt oeffnen, Rueckgaengig), gelten die geladenen Einstellungen.
    // Ein einzelnes eingefuegtes Item uebernimmt dagegen die seiner neuen Spur.
    for (auto* rs : getDocument()->getRegionSequences())
    {
        const auto& regions = rs->getPlaybackRegions();
        if (std::all_of (regions.begin(), regions.end(), [&] (auto* r) { return restored.count (r->template getAudioModification<Modification>()) > 0; }))
            static_cast<Sequence*> (rs)->settings.reset();
    }
    refresh();
    return ! in.failed();
}

//==============================================================================
Renderer::Renderer (Document& d) : juce::ARAPlaybackRenderer (d.getDocumentController()), document (d)
{
    document.addRenderer (this);
}

Renderer::~Renderer() { document.removeRenderer (this); }

void Renderer::prepareToPlay (double rate, int maxBlock, int, juce::AudioProcessor::ProcessingPrecision, AlwaysNonRealtime)
{
    sampleRate = rate;
    blockSize = maxBlock;
    rebuild();
}

void Renderer::releaseResources()
{
    sampleRate = 0.0;
    rebuild();
}

void Renderer::rebuild() { build (nullptr); }

void Renderer::willRemovePlaybackRegion (ARA::PlugIn::PlaybackRegion* r) noexcept
{
    build (static_cast<juce::ARAPlaybackRegion*> (r));
}

void Renderer::build (const juce::ARAPlaybackRegion* without)
{
    auto next = std::make_unique<Scene>();
    if (sampleRate > 0.0)
    {
        std::map<Take*, std::shared_ptr<juce::BufferingAudioReader>> streams;
        int needed = 16;
        for (auto* r : getPlaybackRegions())
        {
            if (r == without || r->getDurationInPlaybackTime() <= 0.0 || r->getDurationInAudioModificationTime() <= 0.0)
                continue;
            auto* m = r->getAudioModification<Modification>();
            auto& source = sourceOf (m->getAudioSource());
            Item item;
            item.play = r->getSampleRange (sampleRate);
            item.sourceStart = (double) r->getStartInAudioModificationSamples();
            item.step = source.getSampleRate() / sampleRate;
            // Rittmeister meldet keine Zeitdehnung. Kommt trotzdem ein gestrecktes Item, bleibt es im Takt
            // und aendert wie ein Band die Tonhoehe.
            const double stretch = r->getDurationInAudioModificationTime() / r->getDurationInPlaybackTime();
            if (std::abs (stretch - 1.0) > 1.0e-6)
                item.step *= stretch;
            item.channels = juce::jlimit (1, 2, source.getChannelCount());
            item.clip = m->clip;
            item.curve = m->clip->getCurve();
            item.data = source.take->getData();
            if (item.data == nullptr || item.data->audio.getNumSamples() == 0)
            {
                auto& stream = streams[source.take.get()];
                if (stream == nullptr && source.isSampleAccessEnabled())
                    stream = std::make_shared<juce::BufferingAudioReader> (new juce::ARAAudioSourceReader (&source), *streamThread,
                                                                           juce::jmax (4 * blockSize, (int) (2.0 * source.getSampleRate())));
                item.stream = stream;
            }
            needed = juce::jmax (needed, (int) std::ceil (blockSize * item.step) + 2 * Resampler::reach (item.step) + 4);
            next->items.push_back (std::move (item));
        }
        next->source.setSize (2, needed);
        next->faded.setSize (2, needed);
    }
    {
        const juce::SpinLock::ScopedLockType lock (sceneLock);
        // Laufende Kurven behalten, sonst entfaellt das Ueberblenden auf die neue.
        if (scene != nullptr)
            for (auto& item : next->items)
                for (const auto& before : scene->items)
                    if (before.clip == item.clip && before.curve != nullptr)
                        item.curve = before.curve;
        std::swap (scene, next);
    }
} // die alte Szene stirbt hier, nicht im Audio-Thread

bool Renderer::readSource (Item& item, juce::AudioBuffer<float>& into, juce::int64 start, int n, bool realtime)
{
    if (item.data == nullptr)
        item.data = item.clip->take->tryGetData();
    if (item.data != nullptr && item.data->audio.getNumSamples() > 0)
    {
        const auto& audio = item.data->audio;
        const auto from = juce::jlimit ((juce::int64) 0, (juce::int64) audio.getNumSamples(), start);
        const auto to = juce::jlimit (from, (juce::int64) audio.getNumSamples(), start + n);
        into.clear (0, n);
        for (int ch = 0; ch < item.channels && to > from; ++ch)
            into.copyFrom (ch, (int) (from - start), audio, juce::jmin (ch, audio.getNumChannels() - 1), (int) from, (int) (to - from));
        return true;
    }
    if (item.stream == nullptr)
        return false;
    item.stream->setReadTimeout (realtime ? 0 : 10000);
    if (! item.stream->read (into.getArrayOfWritePointers(), item.channels, start, n))
        return false;
    for (int ch = 0; ch < item.channels; ++ch)
    {
        auto* x = into.getWritePointer (ch);
        for (int i = 0; i < n; ++i)
            if (! std::isfinite (x[i]))
                x[i] = 0.0f;
    }
    return true;
}

bool Renderer::render (Item& item, Scene& s, juce::AudioBuffer<float>& out, int offset, juce::int64 start, int n, bool realtime)
{
    const double position = item.sourceStart + (double) (start - item.play.getStart()) * item.step;
    const bool direct = item.step == 1.0;
    const int reach = direct ? 0 : Resampler::reach (item.step);
    const auto first = (juce::int64) std::floor (position) - reach;
    const int count = direct ? n : (int) ((juce::int64) std::floor (position + (n - 1) * item.step) - first) + reach + 2;
    if (count > s.source.getNumSamples() || ! readSource (item, s.source, first, count, realtime))
        return false;

    // Neue Kurve: in diesem Block von der alten hinueberblenden, sonst knackt es beim Drehen.
    const auto next = item.clip->getCurve();
    if (! realtime)
        item.curve = next; // beim Rendern gilt sie ab dem ersten Sample
    const auto ride = [&] (const std::shared_ptr<const Curve>& c, juce::AudioBuffer<float>& b) {
        if (c != nullptr)
            froebl::RideGain (c->db, c->blockLength).process (b.getArrayOfWritePointers(), item.channels, first, count);
    };
    if (next != item.curve)
    {
        for (int ch = 0; ch < item.channels; ++ch)
            s.faded.copyFrom (ch, 0, s.source, ch, 0, count);
        ride (item.curve, s.faded);
        ride (next, s.source);
        for (int ch = 0; ch < item.channels; ++ch)
        {
            s.source.applyGainRamp (ch, 0, count, 0.0f, 1.0f);
            s.source.addFromWithRamp (ch, 0, s.faded.getReadPointer (ch), count, 1.0f, 0.0f);
        }
        item.curve = next;
    }
    else
        ride (item.curve, s.source);

    const int outputs = juce::jmin (2, out.getNumChannels());
    for (int o = 0; o < outputs; ++o)
        for (int ch = 0; ch < item.channels; ++ch)
        {
            // Mono geht auf beide Seiten, Stereo auf einer Monospur wird gemittelt.
            if (outputs == 2 && item.channels == 2 && ch != o)
                continue;
            const float gain = outputs == 1 && item.channels == 2 ? 0.5f : 1.0f;
            if (direct)
                out.addFrom (o, offset, s.source, ch, 0, n, gain);
            else
                Resampler::get().add (s.source.getReadPointer (ch), position - (double) first, item.step, out.getWritePointer (o, offset), n, gain);
        }
    return true;
}

bool Renderer::processBlock (juce::AudioBuffer<float>& buffer, juce::AudioProcessor::Realtime realtime,
                             const juce::AudioPlayHead::PositionInfo& position) noexcept
{
    const bool live = realtime == juce::AudioProcessor::Realtime::yes;
    buffer.clear();
    if (! position.getIsPlaying())
        return true;
    if (! live)
        document.engine.waitUntilSettled (120000); // beim Rendern zaehlt nur das fertige Ergebnis

    const juce::SpinLock::ScopedLockType lock (sceneLock);
    if (scene == nullptr)
        return true;
    bool ok = true;
    const auto block = juce::Range<juce::int64>::withStartAndLength (position.getTimeInSamples().orFallback (0), buffer.getNumSamples());
    for (auto& item : scene->items)
    {
        const auto part = block.getIntersectionWith (item.play);
        if (! part.isEmpty())
            ok = render (item, *scene, buffer, (int) (part.getStart() - block.getStart()), part.getStart(), (int) part.getLength(), live) && ok;
    }
    return ok;
}
} // namespace rm

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<rm::Document>();
}
