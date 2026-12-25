# Stand Rittmeister

25.12.2026, Version 0.1.0

## Entscheidungen des Nutzers

- Name „Rittmeister“, Repo öffentlich.
- Nur trockene Vocals, reines Riding mit ARA.
- Regler gelten für die ganze Spur. Handkorrektur je Phrase reicht für Version 1.
- TEMPO „Wort“ und STÄRKE 70 % als Startwerte.

## Fertig

- Etappe 1: Regelung (`core/ride`), vom Nutzer gehört.
- Etappe 2: ARA-Gerüst mit einfacher Oberfläche. Unter Linux geprüft: Ton samplegenau gegen den Rechenkern, Schneiden, Verschieben, Speichern, Laden, andere Abtastrate, 300 Umbauten während der Wiedergabe, pluginval Stufe 10.
- Handkorrektur ist im Modell und in der Projektdatei schon da, nur die Bedienung fehlt.

- Windows-Build: alle Prüfungen und pluginval bestanden, siehe letzter Lauf unter Actions. Die DLL bleibt bis zum Ende des Hosts geladen (`Engine.cpp`), sonst konnte der Host beim Schließen einfrieren.

## In Reaper zu prüfen

- Erkennt Reaper das Plugin als ARA, auch nach dem Neustart?
- Spur-FX und Item-FX, Schneiden, Verschieben, Kopieren, Rückgängig.
- Speichern und neu öffnen, Rendern gegen Wiedergabe.
- Fades und Item-Lautstärke: Wendet Reaper sie auf den Ton des Plugins an?
- Gestreckte Items: Rittmeister meldet keine Zeitdehnung. Kommt trotzdem eines, bleibt es im Takt, ändert aber die Tonhöhe. Das Fenster weist darauf hin.
- Last und Analysezeit auf dem Phenom.

## Danach

- Etappe 3: Kurve mit der Maus je Phrase, beige Sampler-Optik.
- Etappe 4: Härtetest mit einem echten Projekt, dann 1.0.

## Bekannte Grenzen

- Dieselbe Bearbeitung auf zwei Spuren (in Reaper geteilte Kopien) hat nur eine Kurve, es gilt die der letzten Spur.
- Aufnahmen über 512 MB (rund 47 Minuten mono bei 48 kHz) werden laufend gelesen statt im Speicher gehalten.
- Geflüstertes wird nicht geregelt.
