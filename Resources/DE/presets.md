Zwölf Schnellzugriff-Plätze (**F1–F12**) zum Umschalten von Presets im laufenden Betrieb — ideal fürs Live-Spiel.

Jeder Platz ist der gleichnamigen Funktionstaste auf deiner Tastatur zugeordnet.

**Preset laden**

- Funktionstaste **F1–F12** kurz **tippen** — das belegte Preset lädt sofort, auch während Noten klingen.
- Oder auf einen Button **klicken**. Ein leerer Platz macht nichts.
- Der Name des geladenen Presets erscheint wie gewohnt in der Kopfzeile.
- Ist in LAYERS **nur B** an, lädt eine Taste oder ein Button nur den Klang nach B (siehe Hilfe zu LAYERS).
- Das Rack zeigt, was das Preset nutzt: Module, die es ausgeschaltet lässt, werden ausgeblendet. MASTER BUS, KEYBOARD und die Anzeigen bleiben. **MODULES** in der Kopfzeile holt jedes Modul zurück; ein **Doppelklick** darauf blendet alle ausgeschalteten Module aus und klappt leer gewordene Zonen ein.
- Im **MODULES**-Panel lässt Tippen nur die Module stehen, deren Name den Text enthält; **Esc** holt alle zurück. Jede Zone listet ihre Module von A bis Z; die Reihenfolge im Rack ändert sich dort nicht.
- Ein Rack, das höher ist als der Bildschirm, rollt: Mausrad über einem Titel, einem Zonen-Kopf oder freier Fläche drehen oder den Balken am rechten Rand ziehen. Über einem Regler dreht das Rad den Regler.
- **<<** / **>>** oben rechts im Fenster (im DAW: in der Kopfzeile) machen alles eine Stufe kleiner oder größer (0.6 bis 1.0). Die Größe hängt nicht mehr davon ab, wie viele Module zu sehen sind.

**Belegen / ändern**

- Funktionstaste **zweimal schnell hintereinander drücken**, oder
- Button **doppelklicken**.

Es öffnet sich ein Datei-Dialog im Presets-Ordner — wähle das `.jass`-Preset für diese Taste.

**Auf dem Button**

- Der belegte Preset-Name wird angezeigt; ein **blauer Punkt** markiert einen belegten Platz.
- Beim **Überfahren** mit der Maus scrollt der volle Name durch, falls er nicht ganz passt.

Die Belegungen sind eine **globale** Einstellung (in `PresetBanks.json` gespeichert), unabhängig vom geladenen Preset — sie bleiben beim Preset-Wechsel erhalten und überstehen einen Neustart.

Wurde die Preset-Datei eines Platzes umbenannt oder gelöscht, meldet die Taste das einmal und räumt den Platz. Der **DELETE**-Knopf in der Kopfzeile löscht eine Preset-Datei ganz (in den Papierkorb) und räumt ihre Taste gleich mit.

Ab Werk sind **F1–F4 mit den vier Demo-Presets vorbelegt** (Matrix Demo, Matrix Demo 2, FX Motion, Helikopter). **Shift + ↺** an diesem Modul stellt die Werksbelegung wieder her — ebenso der **RESET** in der Kopfzeile, der alle Module auf einmal zurücksetzt.

**MIDI wohnt am STEP SEQ.** Diese Dialoge behandeln nur ganze Presets (`.jass`). Um nur die Figur des Sequenzers als MIDI-Datei zu laden oder zu speichern, dienen **LOAD MIDI / SAVE MIDI** in der Titelzeile des STEP-SEQ-Moduls.
