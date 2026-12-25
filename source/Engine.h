#pragma once
// Rechnet im Hintergrund: liest Aufnahmen ueber ARA, analysiert sie und berechnet die Regelkurven.
// Kennt keine ARA-Objekte ausser dem Leser einer Aufnahme. So darf der Audio-Thread die Ergebnisse
// benutzen, waehrend der Host das Projekt umbaut.
//
//  Message-Thread  gibt den Plan vor (setPlan) und meldet Aufnahmen an (Take::setReader).
//  Eigener Thread  laedt und rechnet, unabhaengig vom Message-Thread. Wichtig beim Rendern: Dort ist
//                  der Message-Thread oft blockiert.
//  Audio-Thread    holt sich nur fertige Kurven (Clip::getCurve).
#include "core/ride/VocalRide.h"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>

namespace rm
{
struct Settings
{
    froebl::RideSettings ride;
    bool active = true;

    bool operator== (const Settings& o) const noexcept
    {
        return active == o.active && ride.autoTarget == o.ride.autoTarget && ride.targetLufs == o.ride.targetLufs
            && ride.strength == o.ride.strength && ride.rangeDb == o.ride.rangeDb && ride.tempo == o.ride.tempo;
    }
};

/** Korrektur von Hand fuer die Phrase, die diese Stelle der Aufnahme enthaelt. */
struct HandGain
{
    juce::int64 sample;
    float db;
};

struct Curve
{
    std::vector<float> db;
    int blockLength;
};

/** Eine Aufnahme (Datei). */
class Take
{
public:
    struct Data
    {
        froebl::RideAnalysis analysis;
        std::vector<float> peaks;           // Spitze je Block, fuers Bild
        juce::AudioBuffer<float> audio;     // leer, wenn die Aufnahme zu gross fuer den Speicher ist
    };

    /** Message-Thread. Der Leser gehoert dem Aufrufer; vor dem Loeschen setReader (nullptr). */
    void setReader (juce::AudioFormatReader* newReader);
    /** Inhalt hat sich geaendert: neu laden, sobald ein Leser da ist. */
    void forget();
    /** nullptr, solange nichts geladen ist. */
    std::shared_ptr<const Data> getData() const;
    /** Fuer den Audio-Thread: wartet nie, liefert dann nullptr. */
    std::shared_ptr<const Data> tryGetData() const;

private:
    friend class Engine;
    mutable std::mutex mutex; // haelt auch das Lesen an, solange setReader wechselt
    juce::AudioFormatReader* reader = nullptr;
    std::shared_ptr<const Data> data;
    int version = 0;
    bool wanted = false;
};

/** Eine ARA-Bearbeitung (Audio Modification): eine Aufnahme mit ihrer Kurve. */
class Clip
{
public:
    explicit Clip (std::shared_ptr<Take> t) : take (std::move (t)) {}
    const std::shared_ptr<Take> take;

    /** Jeder Thread. nullptr, solange nichts berechnet ist. */
    std::shared_ptr<const Curve> getCurve() const
    {
        const juce::SpinLock::ScopedLockType lock (spin);
        return curve;
    }

private:
    friend class Engine;
    void publish (std::shared_ptr<const Curve>);
    mutable juce::SpinLock spin;
    std::shared_ptr<const Curve> curve;
    std::vector<std::shared_ptr<const Curve>> old; // damit nie der Audio-Thread Speicher freigibt
};

struct TrackResult
{
    std::atomic<float> targetLufs { 0.0f };
    std::atomic<bool> ready { false };
};

struct TrackPlan
{
    struct Part
    {
        std::shared_ptr<Clip> clip;
        std::vector<HandGain> hand;
        double startSeconds, endSeconds; // benutzter Ausschnitt der Aufnahme
    };
    Settings settings;
    std::vector<Part> parts;
    std::shared_ptr<TrackResult> result;
};

class Engine : private juce::Thread
{
public:
    Engine();
    ~Engine() override;

    void setPlan (std::vector<TrackPlan>);
    /** Nach Take::setReader oder forget. */
    void wake();
    /** true, wenn alles Moegliche geladen und berechnet ist. */
    bool isSettled() const noexcept { return done.load() == requested.load(); }
    /** Nur beim Rendern. */
    bool waitUntilSettled (int milliseconds) const;
    /** Zaehlt mit jedem neuen Ergebnis hoch, fuer die Anzeige. */
    int getRevision() const noexcept { return revision.load(); }

private:
    void run() override;
    bool loadNext (const std::vector<TrackPlan>&);
    bool load (Take&);
    static void compute (const TrackPlan&);

    std::mutex planMutex;
    std::vector<TrackPlan> plan;
    std::atomic<int> requested { 0 }, done { 0 }, revision { 0 };
    juce::int64 maxSamplesInMemory;
};
} // namespace rm
