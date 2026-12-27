# DRAWNFX

VST3-Effekt für Vocals: aufnehmen, Effekt wählen, direkt auf die Wellenform malen.
C++17 / JUCE 9.0.7, für FL Studio unter Windows 10/11 (64 Bit).

## 1. Die .vst3 bekommen

### Weg A: GitHub baut sie (nichts installieren)
1. Kostenloses GitHub-Konto, neues Repository anlegen.
2. Den **Inhalt** dieses Ordners hochladen, inklusive des versteckten Ordners `.github`
   (am einfachsten mit GitHub Desktop).
3. Reiter **Actions** > *Build Windows VST3* abwarten (oder *Run workflow*).
4. Unten beim fertigen Lauf **DRAWNFX-VST3-Windows** herunterladen und entpacken.

### Weg B: Selbst kompilieren
Benötigt: Visual Studio 2022 (Workload "Desktopentwicklung mit C++"), CMake ab 3.22, Git.
Im Projektordner in der "Developer PowerShell":

    cmake -B build -A x64
    cmake --build build --config Release --target DRAWNFX_VST3

Beim ersten Mal wird JUCE automatisch geladen. Ergebnis:
`build\DRAWNFX_artefacts\Release\VST3\DRAWNFX.vst3`

## 2. Installieren
1. Den ganzen Ordner `DRAWNFX.vst3` nach `C:\Program Files\Common Files\VST3\` kopieren.
2. FL Studio: *Options > Manage plugins > Find installed plugins*.
3. DRAWNFX in der Liste favorisieren und im Mixer in einen Slot des Vocal-Inserts laden.

## 3. Bedienung
1. **SYNC** an lassen, **CAPTURE** klicken, dann in FL Play drücken. Aufgenommen wird, was am
   Insert ankommt. FL stoppen oder **STOP REC** beendet die Aufnahme (max. 3 Minuten).
2. Effekt unten wählen und über die Wellenform ziehen. **Doppelklick** malt eine ganze Silbe.
3. Abspielen: in FL (läuft positionsgenau mit) oder mit **PLAY** im Plugin.

| Aktion | So geht's |
|---|---|
| Radieren | Rechtsklick ziehen oder **ERASE** |
| Bereich ändern | **SELECT**, anklicken; Mitte ziehen = verschieben, Kante = kürzen |
| Werte eines Bereichs ändern | auswählen, Regler drehen |
| Löschen / Undo / Redo | Entf / Ctrl+Z / Ctrl+Y (fängt FL die Tasten ab: Buttons nutzen) |
| Zoom / Scrollen | Mausrad / Shift+Mausrad |
| Vergleich | Button **B: PROCESSED** / **A: ORIGINAL** |
| Abspielposition | in die Taktleiste klicken |

Regler rechts: **Intensity** = Stärke aller Effekte, **Amount** = Deckkraft eines Bereichs,
**Fade** = Übergang an den Kanten, **Brush** = Pinselbreite, **Global Mix** = Original/Effekt
(in FL automatisierbar).

**Demon**: Hauptstimme + Sub-Oktave + verstimmte Seitenstimmen, parallele Verzerrung, EQ,
Kompressor, dunkler Hall. **Angel**: Oktave + Chor + Shimmer, Höhenglanz, langer Hall.
Bei beiden klingt der Hall (**Space**) hinter dem gemalten Bereich aus; Space 0% schaltet das ab.

| Effekt | Was drinsteckt |
|---|---|
| Throat | Formant, drei Resonanzen, Growl mit Unteroktave, Breath (Hauch) |
| Reverse | Rückwärts in Slices, Swell (Rückwärts-Hall) |
| Tape | Sättigung mit Bass-Anhebung, Wow/Flutter, Tape Stop, Noise (Rauschen, Knistern) |
| Double | vier Zusatzstimmen mit eigener Verstimmung, Timing und Drift |
| Phone | Bandfilter, Hörer-Resonanz, Kompression, Codec-Verzerrung, Line Noise |
| Rise | Pitch- und Lautstärke-Anstieg, Space (wachsender Hall und Filter) |
| Chop | 4 Rhythmusmuster, Ping Pong (links/rechts) |
| Freeze | Stereo-Freeze mit Hall (Space) |
| Warp | Tempo, Pitch, Wobble, Formant, Width (Stereo-Bewegung) |

Überlappende Bereiche werden in Mal-Reihenfolge nacheinander verarbeitet. Presets enthalten die
Reglerwerte aller Effekte (nicht die gemalten Stellen) und ändern beim Laden auch vorhandene
Bereiche. Eigene Presets: `%APPDATA%\DRAWNFX\Presets`.
Aufnahme und Bereiche werden im FL-Projekt mitgespeichert.

## 4. Grenzen
- DRAWNFX bearbeitet eine **Aufnahme**, nicht das Live-Signal. Effekte wie Reverse brauchen die
  ganze Stelle im Voraus.
- Nach einer Änderung wird im Hintergrund neu berechnet (**RENDERING...**). Lange Bereiche mit
  Pitch-Effekten brauchen einige Sekunden.
- Aufnahmen werden intern in 32-Bit-Float gespeichert; 64-Bit-Hosts werden unterstützt.
- Pitch/Formant nutzt einen eigenen Phase Vocoder. Bei Extremwerten sind Artefakte hörbar.
- Nach dem Verschieben des Clips oder Ändern des Tempos in FL neu aufnehmen.

## 5. Architektur
    src/core/    Regionen + Undo, Phase Vocoder, 12 Effekte, Renderer (ohne JUCE)
    src/plugin/  Audio-Processor, Oberfläche, Wellenform-Editor, Presets
    tests/       DSP- und Plugin-Tests

Der Audio-Thread nimmt nur auf und spielt den fertig berechneten Puffer ab (lock-freie Übergabe,
keine Speicheranforderung). Das Original wird nie verändert.

Tests: `cmake -B build -DDRAWNFX_BUILD_TESTS=ON`, dann bauen und `ctest --test-dir build -C Release`.

## Lizenz-Hinweis
JUCE steht unter AGPLv3 oder einer kommerziellen JUCE-Lizenz. Vor dem Weitergeben oder
Verkaufen des Plugins die Bedingungen prüfen: https://juce.com
