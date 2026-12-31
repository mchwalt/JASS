Acht Perkussionsspuren auf einem Raster mit bis zu 768 Schritten, trocken auf den Master-Bus. Läuft, sobald das Modul eingeschaltet ist — ohne Taste.

- **Das Raster** — **Linksklick setzt einen Schritt und spielt ihn**, Rechtsklick löscht ihn; Ziehen macht weiter, eine HiHat-Reihe ist also eine Geste. Jede Zeile trägt den Namen ihres Instruments. Jeder vierte Schritt ist hinterlegt; Schritte hinter LEN sind gedimmt und bleiben stumm.
- **Pfeile (über den Namen)** — das Raster zeigt vier Spuren auf einmal: umschalten zwischen 1-4 und 5-8. Die verdeckten vier spielen weiter.
- **Spurname** — Klick wählt die Spur (und spielt sie an); der Name der gewählten Spur ist hervorgehoben. Der Balken links vom Namen ist ihr AMP, der Punkt ihr PAN.
- **KIT** — das Sample-Set, aus dem die Spuren spielen; eigenes Set, unabhängig vom SAMPLER.
- **KIT** zeigt die Kits unter ihrer Gruppe - dem Ordner deines Samples-Ordners, in dem sie liegen (`Samples\Drums`); siehe SAMPLER.
- **KIT** zeigt einen Namen mit **(missing)**, wenn das Kit des Presets nicht in deinem Samples-Ordner liegt: PERC bleibt stumm, das Preset behält den Namen. Kit zurücklegen oder ein anderes wählen.
- **LANE** — welche Spur die drei Regler daneben bearbeiten. Steht LANE auf einer verdeckten Spur, schaltet das Raster auf deren Hälfte um.
- **NOTE** — welches Instrument die gewählte Spur spielt. Die Anzeige nennt es beim Namen (Kick, Snare, HH Closed).
- **AMP** — Balance der gewählten Spur gegen die anderen. **PAN** platziert sie.
- **SYNC / RATE / LEN** — Schrittlänge als Notenwert (oder frei), und nach wie vielen Schritten das Muster wiederholt. LEN 16 auf 1/8 sind zwei Takte. SYNC unter einer laufenden STEP-SEQ-Figur geändert: beide beginnen beim nächsten Schritt der Figur wieder auf Schritt 1.
- **VOL** — wie laut das ganze Kit gegen den Rest steht. Mitte = das Kit wie aufgenommen, rechts davon wird verstärkt (ein Schlagzeug ist mit Reserve ausgesteuert, Oszillatoren sind es nicht).
- **VELOCITY** — an: jeder Schritt spielt so stark, wie er aufgenommen wurde; aus: jeder Schritt voll. Ein geklickter Schritt ist immer voll.

**Per Tastatur.** **Shift + Klick** oder **Doppelklick** auf einen Schritt: ein Ring markiert ihn; die angeklickte Spur wird gewählt, der Schlag bleibt, wie er ist (Shift + Klick spielt nichts, der Doppelklick einmal den Schlag). Bei gerastetem COPY kopieren beide stattdessen. Die Tasten schreiben dann ins Raster:

- **Enter** — Schlag an, voll, und spielt ihn; **Shift+Enter** — ein leiser Schlag (leiser zu hören nur mit VELOCITY an); der Ring rückt weiter
- **Leertaste** — Schlag aus, der Ring rückt weiter; hinter LEN springt er auf Schritt 1
- **Rücktaste** — einen Schritt zurück, dieser Schlag aus
- **← / →** — über die Schritte
- **↑ / ↓** — wählen die Spur darüber / darunter (die Regler darunter folgen); nur solange der Ring zu sehen ist, sonst verschieben sie die Oktave
- **Der Ring sitzt auf der gewählten Spur** — LANE drehen oder einen Namen anklicken setzt ihn mit um
- **Esc** — Ring aus; ebenso PERC aus / an, PERC ausgeblendet, LEN bis auf den Schritt des Rings gekürzt, ein Preset, LOAD MIDI, ↺ und ein berührter STEP-SEQ-Schritt
- Die Tasten kommen nur an, solange KEYBOARD an ist.

**Pads (MIDI-Controller, Kanal 10).** Die Noten 36-43 und 44-51 (Pads 1-8, beide Bänke; am MiniLab 3 nur Bank A, Bank B sind Funktions-Pads, siehe Controller-Hilfe (**?** neben der Controller-Auswahl, Standalone)) spielen die Spuren 1-8; andere Noten auf Kanal 10 werden verschluckt. Der Synth bleibt stumm.

- **Andere Keyboards** (Generic-Profil) — eine Note spielt die Spur, deren NOTE sie ist: ein GM-Snare-Pad (38) spielt die Snare-Spur; Noten, die keine Spur hat, werden verschluckt.
- **Anschlag** — wie fest du schlägst, so laut ist der Schlag.
- **Wählen** — in der Standalone-App wählt ein Schlag seine Spur (LANE), das Raster folgt.
- **Wirbel** — ein gehaltenes Pad fester drücken: der Schlag wiederholt sich im Schrittabstand, je fester, desto lauter; loslassen oder nachlassen beendet ihn.
- **Wann** — solange PERC an ist, auch bei STOP; ist PERC aus, bleiben die Pads stumm.
- **In einer DAW** — Noten auf Kanal 10 spielen die Pads.
- **Aufnahme** — siehe REC unten.

Die Drums geben den Takt vor: Läuft PERC, steigt eine aus der Stille gestartete STEP-SEQ-Figur beim nächsten Anfang des Drum-Musters ein statt dort, wo du die Taste gedrückt hast.

PERC läuft nie durch Filter oder Effekte — die sitzen in den Stimmen, und der Beat ist keine. Lädt das Kit eines Presets noch, bleibt es stumm, statt das falsche zu spielen.

**In einer DAW** folgt das Muster dem Host: Es läuft mit dem Transport, sein Schritt ist die Songposition, und STOP im Host hält es an. Zwei JASS-Spuren bleiben so zueinander im Takt.

**REC (Titelzeile, Standalone).** Nimmt die Pads live ins laufende Muster auf — auch Pad B3 (PERC REC), oder am MiniLab Shift + Pad 7, wenn PERC markiert ist.

- **Start** — das Muster läuft (ab Schritt 1, wenn es stand); das Raster ist umrahmt und zeigt REC.
- **Timing** — jeder Schlag landet auf dem nächstgelegenen Schritt; er klingt beim Schlagen, nicht doppelt.
- **Overdub** — jeder Durchlauf kommt zum letzten dazu; ein Schlag setzt nur den Schritt seiner Spur. Ein neuer Schlag auf einen aufgenommenen Schritt ersetzt dessen Stärke.
- **Wirbel** — jede Wiederholung wird auf ihren Schritt geschrieben, so stark wie der Druck.
- **Ende** — nochmal REC: Aufnahme aus, das Muster läuft weiter. STOP beendet beides.
- **Rückgängig** — PERCs ↺ holt das Raster wie geladen oder zuletzt gespeichert zurück (alle Takes seither sind weg).
- **Stärke** — die Stärke jedes Schlags wird gespeichert, zu hören ist sie nur mit VELOCITY an; dann zeigen sich leisere Schläge auch blasser.

**STOP / COPY / x2 (Titelzeile).** **STOP** hält das Pattern an, zum Editieren: Klicks ins Raster spielen den Schlag weiter einzeln, der Playhead geht aus; nochmal STOP startet auf Schritt 1 (ebenso das Laden eines Presets), und eine laufende STEP-SEQ-Figur setzt mit diesem Downbeat neu ein. **COPY** rastet einen Kopiermodus ein: Quell-Step anklicken — die ganze Spalte über alle acht Spuren — und jeder weitere Klick stempelt sie dorthin. Rechtsklick wählt eine neue Quelle; nochmal COPY beendet. **x2** hängt das Pattern hinter sich selbst und verdoppelt LEN (bis 768): derselbe Takt nochmal, dann die Kopie variieren.

**LOAD MIDI / SAVE MIDI (Titelzeile).** Der Beat als Drum-MIDI-Datei, für eine DAW oder eine Beat-Sammlung. Nur das Raster reist; das Kit und der Rest des Klangs bleiben. Die Dialoge öffnen dort, wo zuletzt geladen oder gespeichert wurde, beim ersten Mal in `%AppData%\JASS\MIDI`; **Shift + Klick** auf den Knopf öffnet wieder dort, **Shift + Reset** des Moduls vergisst den gemerkten Ordner.

- **LOAD** — ersetzt Raster, LEN und SYNC; PERC schaltet sich ein und spielt sofort (in einer DAW, sobald der Transport läuft), im aktuellen Tempo. Sonst bricht nichts ab.
- **Welche Noten** — jede Spur nimmt die Noten ihrer NOTE; hat die Datei Noten auf Kanal 10, nur diese.
- **Übersprungene Noten** — Noten, die keine Spur spielt, werden übersprungen und genannt. Um sie zu laden: die NOTE einer Spur auf diese Trommel stellen und noch einmal laden.
- **Raster** — ein mit JASS gespeicherter Beat kommt in seinem eigenen SYNC zurück; andere Dateien bekommen 1/16 oder 1/8T (Shuffle, Triolen), je nachdem, was passt. Eine frei eingespielte Datei wird abgelehnt: erst in der DAW quantisieren.
- **Länge** — ganze Takte, ab dem ersten Takt mit einem Schlag; über 768 Schritte kommen die ersten Takte, die passen.
- **SAVE** — Kanal 10, jeder Schlag mit seiner Stärke, in PERCs SYNC (Free speichert als 1/16) und im aktuellen Tempo, LEN lang. Ein leerer Beat lässt sich nicht speichern.
- **Rückgängig** — PERCs ↺ holt das Raster wie mit dem Preset geladen zurück.

**Seiten (< 1/16 >, Titelzeile).** Das Raster zeigt eine Seite à 48 Schritte; **< / >** blättern durch sechzehn Seiten (die Schrittnummern sagen, wo du bist). Die Anzeige nennt Seite / Seiten, ein Punkt markiert die spielende Seite. Mit gerastetem **FOLLOW** blättert die Ansicht mit dem Beat mit; von Hand blättern pausiert FOLLOW — erneut rasten springt zurück und folgt wieder. COPY arbeitet über Seiten hinweg: Quelle wählen, Seite wechseln, stempeln.
