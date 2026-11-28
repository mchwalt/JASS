Acht Perkussionsspuren auf einem Raster mit bis zu 768 Schritten, trocken auf den Master-Bus. Läuft, sobald das Modul eingeschaltet ist — ohne Taste.

- **Das Raster** — **Linksklick setzt einen Schritt und spielt ihn**, Rechtsklick löscht ihn; Ziehen macht weiter, eine HiHat-Reihe ist also eine Geste. Jede Zeile trägt den Namen ihres Instruments. Jeder vierte Schritt ist hinterlegt; Schritte hinter LEN sind gedimmt und bleiben stumm.
- **Pfeile (über den Namen)** — das Raster zeigt vier Spuren auf einmal: umschalten zwischen 1-4 und 5-8. Die verdeckten vier spielen weiter.
- **Spurname** — Klick wählt die Spur (und spielt sie an); der Name der gewählten Spur ist hervorgehoben. Der Balken links vom Namen ist ihr AMP, der Punkt ihr PAN.
- **KIT** — das Sample-Set, aus dem die Spuren spielen; eigenes Set, unabhängig vom SAMPLER.
- **LANE** — welche Spur die drei Regler daneben bearbeiten. Steht LANE auf einer verdeckten Spur, schaltet das Raster auf deren Hälfte um.
- **NOTE** — welches Instrument die gewählte Spur spielt. Die Anzeige nennt es beim Namen (Kick, Snare, HH Closed).
- **AMP** — Balance der gewählten Spur gegen die anderen. **PAN** platziert sie.
- **SYNC / RATE / LEN** — Schrittlänge als Notenwert (oder frei), und nach wie vielen Schritten das Muster wiederholt. LEN 16 auf 1/8 sind zwei Takte.
- **VOL** — wie laut das ganze Kit gegen den Rest steht. Mitte = das Kit wie aufgenommen, rechts davon wird verstärkt (ein Schlagzeug ist mit Reserve ausgesteuert, Oszillatoren sind es nicht).

**Pads (MIDI-Controller, Kanal 10).** Die Noten 36-43 und 44-51 (Pads 1-8, beide Bänke) spielen die Spuren 1-8; andere Noten auf Kanal 10 werden verschluckt. Der Synth bleibt stumm.

- **Andere Keyboards** (Generic-Profil) — eine Note spielt die Spur, deren NOTE sie ist: ein GM-Snare-Pad (38) spielt die Snare-Spur; Noten, die keine Spur hat, werden verschluckt.
- **Anschlag** — wie fest du schlägst, so laut ist der Schlag.
- **Wählen** — in der Standalone-App wählt ein Schlag seine Spur (LANE), das Raster folgt.
- **Wirbel** — ein gehaltenes Pad fester drücken: der Schlag wiederholt sich im Schrittabstand, je fester, desto lauter; loslassen oder nachlassen beendet ihn.
- **Wann** — solange PERC an ist, auch bei STOP; ist PERC aus, bleiben die Pads stumm.
- **In einer DAW** — Noten auf Kanal 10 spielen die Pads.
- **Keine Aufnahme** — Pad-Schläge setzen keine Schritte ins Raster.

Die Drums geben den Takt vor: Läuft PERC, steigt eine aus der Stille gestartete STEP-SEQ-Figur beim nächsten Anfang des Drum-Musters ein statt dort, wo du die Taste gedrückt hast.

PERC läuft nie durch Filter oder Effekte — die sitzen in den Stimmen, und der Beat ist keine. Lädt das Kit eines Presets noch, bleibt es stumm, statt das falsche zu spielen.

**In einer DAW** folgt das Muster dem Host: Es läuft mit dem Transport, sein Schritt ist die Songposition, und STOP im Host hält es an. Zwei JASS-Spuren bleiben so zueinander im Takt.

**STOP / COPY / x2 (Titelzeile).** **STOP** hält das Pattern an, zum Editieren: Klicks ins Raster spielen den Schlag weiter einzeln, der Playhead geht aus; nochmal STOP startet auf Schritt 1, und eine laufende STEP-SEQ-Figur setzt mit diesem Downbeat neu ein. **COPY** rastet einen Kopiermodus ein: Quell-Step anklicken — die ganze Spalte über alle acht Spuren — und jeder weitere Klick stempelt sie dorthin. Rechtsklick wählt eine neue Quelle; nochmal COPY beendet. **x2** hängt das Pattern hinter sich selbst und verdoppelt LEN (bis 768): derselbe Takt nochmal, dann die Kopie variieren.

**Seiten (< 1/16 >, Titelzeile).** Das Raster zeigt eine Seite à 48 Schritte; **< / >** blättern durch sechzehn Seiten (die Schrittnummern sagen, wo du bist). Die Anzeige nennt Seite / Seiten, ein Punkt markiert die spielende Seite. Mit gerastetem **FOLLOW** blättert die Ansicht mit dem Beat mit; von Hand blättern pausiert FOLLOW — erneut rasten springt zurück und folgt wieder. COPY arbeitet über Seiten hinweg: Quelle wählen, Seite wechseln, stempeln.
