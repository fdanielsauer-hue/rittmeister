#include "Engine.h"
#if JUCE_WINDOWS
 #define NOMINMAX
 #define WIN32_LEAN_AND_MEAN
 #include <windows.h>
#endif

namespace rm
{
void Take::setReader (juce::AudioFormatReader* newReader)
{
    const std::lock_guard lock (mutex);
    reader = newReader;
    wanted = reader != nullptr && data == nullptr;
}

void Take::forget()
{
    const std::lock_guard lock (mutex);
    data = nullptr;
    ++version;
    wanted = reader != nullptr;
}

std::shared_ptr<const Take::Data> Take::getData() const
{
    const std::lock_guard lock (mutex);
    return data;
}

std::shared_ptr<const Take::Data> Take::tryGetData() const
{
    const std::unique_lock lock (mutex, std::try_to_lock);
    return lock.owns_lock() ? data : nullptr;
}

void Clip::publish (std::shared_ptr<const Curve> next)
{
    {
        const juce::SpinLock::ScopedLockType lock (spin);
        std::swap (curve, next);
    }
    if (next != nullptr)
        old.push_back (std::move (next));
    std::erase_if (old, [] (const auto& c) { return c.use_count() == 1; });
}

/** Haelt die DLL bis zum Ende des Hosts geladen. Sonst friert der Host ein, wenn er sie mit dem letzten Plugin
    freigibt, waehrend das ARA-Projekt noch lebt: Der endende Rechen-Thread entlaedt sie dann selbst und wartet
    dabei auf den Thread, der gerade auf ihn wartet. */
static void keepLoaded()
{
   #if JUCE_WINDOWS
    HMODULE self = nullptr;
    GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR> (&keepLoaded), &self);
   #endif
}

Engine::Engine() : juce::Thread ("Rittmeister")
{
    keepLoaded();
    // 512 MB je Aufnahme: 47 Minuten mono bei 48 kHz. Groessere liest die Tonausgabe laufend vom Host.
    const auto megabytes = juce::SystemStats::getEnvironmentVariable ("RITTMEISTER_RAM_MB", "512").getLargeIntValue();
    maxSamplesInMemory = megabytes * 1024 * 1024 / (juce::int64) sizeof (float);
    startThread (juce::Thread::Priority::normal);
}

Engine::~Engine() { stopThread (20000); }

void Engine::setPlan (std::vector<TrackPlan> next)
{
    {
        const std::lock_guard lock (planMutex);
        plan = std::move (next);
    }
    wake();
}

void Engine::wake()
{
    ++requested;
    notify();
}

bool Engine::waitUntilSettled (int milliseconds) const
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) milliseconds;
    while (! isSettled())
    {
        if (juce::Time::getMillisecondCounter() > end)
            return false;
        juce::Thread::sleep (2);
    }
    return true;
}

void Engine::run()
{
    while (! threadShouldExit())
    {
        const int goal = requested.load();
        if (goal == done.load())
        {
            wait (-1);
            continue;
        }
        std::vector<TrackPlan> now;
        {
            const std::lock_guard lock (planMutex);
            now = plan;
        }
        const bool more = loadNext (now);
        for (const auto& t : now)
            compute (t);
        ++revision;
        if (! more)
            done.store (goal);
    }
}

/** Laedt hoechstens eine Aufnahme, damit die Regler dazwischen wirken. true, wenn noch welche warten. */
bool Engine::loadNext (const std::vector<TrackPlan>& now)
{
    bool loaded = false;
    for (const auto& t : now)
        for (const auto& p : t.parts)
        {
            bool wanted;
            {
                const std::lock_guard lock (p.clip->take->mutex);
                wanted = p.clip->take->wanted;
            }
            if (! wanted)
                continue;
            if (loaded)
                return true;
            load (*p.clip->take);
            loaded = true;
        }
    return false;
}

bool Engine::load (Take& take)
{
    constexpr int chunk = 32768;
    int version, channels;
    juce::int64 length;
    double rate;
    {
        const std::lock_guard lock (take.mutex);
        take.wanted = false; // auch bei einem Fehler: setReader meldet sie wieder an
        if (take.reader == nullptr)
            return false;
        version = take.version;
        length = take.reader->lengthInSamples;
        channels = juce::jlimit (1, 2, (int) take.reader->numChannels);
        rate = take.reader->sampleRate;
    }

    auto data = std::make_shared<Take::Data>();
    const bool keep = length * channels <= maxSamplesInMemory;
    juce::AudioBuffer<float> part (channels, chunk);
    if (keep)
        data->audio.setSize (channels, (int) length);

    froebl::RideAnalyzer analyzer;
    analyzer.prepare (rate, 4096);
    const int block = juce::jmax (1, (int) std::lround (0.01 * rate));
    data->peaks.assign ((size_t) (length / block + 1), 0.0f);
    for (juce::int64 pos = 0; pos < length; pos += chunk)
    {
        if (threadShouldExit())
            return false;
        const int n = (int) juce::jmin ((juce::int64) chunk, length - pos);
        {
            const std::lock_guard lock (take.mutex);
            if (take.version != version || take.reader == nullptr
                || ! take.reader->read (part.getArrayOfWritePointers(), channels, pos, n))
                return false;
        }
        for (int ch = 0; ch < channels; ++ch)
        {
            auto* x = part.getWritePointer (ch);
            for (int i = 0; i < n; ++i)
            {
                if (! std::isfinite (x[i]))
                    x[i] = 0.0f;
                auto& peak = data->peaks[(size_t) ((pos + i) / block)];
                peak = juce::jmax (peak, std::abs (x[i]));
            }
            if (keep)
                data->audio.copyFrom (ch, (int) pos, part, ch, 0, n);
        }
        analyzer.process (part.getArrayOfReadPointers(), channels, n);
    }
    data->analysis = analyzer.finish();

    const std::lock_guard lock (take.mutex);
    if (take.version != version)
        return false;
    take.data = std::move (data);
    return true;
}

void Engine::compute (const TrackPlan& t)
{
    std::vector<std::shared_ptr<const Take::Data>> data;
    std::vector<froebl::RidePart> used;
    for (const auto& p : t.parts)
    {
        data.push_back (p.clip->take->getData());
        if (data.back() != nullptr)
            used.push_back ({ &data.back()->analysis, (int) std::floor (100.0 * p.startSeconds), (int) std::ceil (100.0 * p.endSeconds) });
    }
    const double target = froebl::rideTarget (used, t.settings.ride);
    t.result->targetLufs.store ((float) target);
    t.result->ready.store (! used.empty());

    for (size_t i = 0; i < t.parts.size(); ++i)
    {
        if (data[i] == nullptr)
            continue;
        const auto& p = t.parts[i];
        bool earlier = false; // dieselbe Bearbeitung in mehreren Items: einmal rechnen
        for (size_t k = 0; k < i; ++k)
            earlier = earlier || t.parts[k].clip == p.clip;
        if (earlier)
            continue;
        const auto& a = data[i]->analysis;
        auto curve = std::make_shared<Curve>();
        curve->blockLength = a.blockLength;
        if (t.settings.active)
        {
            std::vector<float> hand (a.phrases.size(), 0.0f);
            for (const auto& h : p.hand)
                for (size_t k = 0; k < a.phrases.size(); ++k)
                    if (h.sample / a.blockLength >= a.phrases[k].first && h.sample / a.blockLength <= a.phrases[k].last)
                        hand[k] = h.db;
            curve->db = froebl::rideCurve (a, t.settings.ride, target, hand);
        }
        else
            curve->db.assign ((size_t) juce::jmax (1, a.numBlocks()), 0.0f);
        p.clip->publish (std::move (curve));
    }
}
} // namespace rm
