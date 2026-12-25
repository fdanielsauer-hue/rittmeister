# Rittmeister

Vocal-Rider mit ARA, VST3 für Reaper (Windows). JUCE 9.0.7, ARA-SDK 2.3.0, Regelung aus `core/ride`.

**Dieses Repo ist öffentlich, froeblcore ist privat.** Aus froeblcore nichts hierher kopieren: keinen Code, keine Captures, keine Grafiken, keine Messnotizen. Es ist nur als Submodul verwiesen. Keine Aufnahmen des Nutzers einchecken.

**Grundregeln und Messwerte stehen in froeblcore** (`fdanielsauer-hue/froeblcore`): dort `CLAUDE.md`, `docs/PROJEKTE.md` und `docs/ERKENNTNISSE.md` (Abschnitte „Vocals ausgleichen“ und „ARA mit JUCE“). Ist das Repo in der Sitzung nicht da, zuerst hinzufügen oder danach fragen.

Antworten, Doku und Commits auf Deutsch. **Zuerst lesen:** `docs/STAND.md`.

## Feste Regeln

- Nur SSE2 (AMD Phenom II), Windows nur mit clang-cl, kein LTO.
- Reines Riding: kein De-Esser, kein Atemfilter, keine Farbe, kein Limiter.
- Hersteller-, Plugin-Code und ARA-IDs nie ändern. Neue Daten im Archiv hinten an den Block je Bearbeitung hängen.
- Einstellungen nie als Plugin-Parameter. Sie liegen im ARA-Modell (`source/Model.h`), weil Reaper je Spur und je Item eigene Instanzen anlegt.
- Startwerte STÄRKE 70 %, BEREICH ±6 dB, TEMPO Wort, ZIEL AUTO (vom Nutzer gehört und freigegeben).

## Bauen und prüfen (Linux)

```bash
apt-get install -y libasound2-dev libx11-dev libxext-dev libfreetype-dev libfontconfig1-dev xvfb ninja-build
git submodule update --init --depth 1
cmake -S . -B build -G Ninja -DFROEBLCORE_BUILD_TESTS=OFF && cmake --build build
xvfb-run -a build/rm_check_artefacts/Release/rm_check bilder build/Rittmeister_artefacts/Release/VST3/Rittmeister.vst3
```

`rm_check` ist ein kleiner ARA-Host. Mit `RITTMEISTER_WAV=<Datei>` legt er zusätzlich ein Bild mit einer echten Aufnahme ab.

Windows baut GitHub Actions: mit `[skip ci]` nach `main`, dann einmal `gh workflow run build.yml`. Braucht das Secret `FROEBLCORE_TOKEN`.
