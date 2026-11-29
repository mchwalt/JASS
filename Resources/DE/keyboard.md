Die Bildschirm-Klaviatur zum Spielen von Noten per Maus oder Computer-Tastatur.

**88 Tasten, A0–C8** — der volle Klavierumfang, gleiches Schema wie ein Flügel oder ein 88er-Digitalpiano. MIDI-Eingang ist davon nicht begrenzt: Noten außerhalb des sichtbaren Bereichs klingen trotzdem.

Blende dieses Modul aus (über das **MODULES**-Menü oder das Customization-Panel), wenn du über eine externe MIDI-Tastatur spielst — Ausblenden behält alle Einstellungen, auch BEND A / BEND B, nur lassen sich die beiden dann nicht drehen.

**Computer-Tastatur**

Gespielt wird über die volle Breite der Buchstabentasten: die **Grundreihe** (`a s d f g h j k l ö ä #`) sind die weißen Tasten, die **obere Reihe** darüber (`w e t z u o p +`) die schwarzen — rund 2½ Oktaven.

- **↑ / ↓ Pfeiltaste** — verschiebt den gesamten Bereich eine Oktave hoch / runter
- **Leertaste** — Karplus-String erneut anzupfen

Die Klaviatur muss den Fokus haben, damit die Buchstabentasten klingen (holt ihn beim Start automatisch; einmal draufklicken, falls die Tasten nicht mehr reagieren).

**Akkorde**

Normale Tastaturen verschlucken manche Dreier-Kombinationen — der dritte Ton kommt nie an. Oktave verschieben oder über MIDI spielen; die Buchstabentasten senden zudem eine feste Anschlagstärke.

**Pitch-Bend und Mod-Wheel**

Die zwei Räder links der Tasten zeigen, wo Pitch- und Mod-Strip (oder -Rad) einer MIDI-Tastatur stehen, und lassen sich mit der Maus ziehen. Hardware-Strips kommen nur in der Standalone-App bei JASS an; die Räder auf dem Bildschirm wirken auch in einer DAW.

- **PITCH** — nach oben / unten ziehen biegt; springt beim Loslassen zur Mitte zurück; biegt gehaltene und sequenzierte Noten (ARP, STEP SEQ) gleichermaßen
- **MOD** — ziehen setzt das Mod Wheel; es bleibt, wo du es lässt
- **BEND A / BEND B** — Bend-Bereich je Layer in Halbtönen, nach oben wie nach unten: 0–24, Standard 2; 0 = kein Bend; jeder Regler bewegt nur seinen Layer, auch bei A+B
- **Nicht gebogen** — PERC, KARPLUS (die Tonhöhe steht mit dem Anzupfen fest), der Auto-Play-Drone und die Step-Vorschau
- **Mod-Strip** — die MOD-MATRIX-Quelle **Mod Wheel**: dorthin routen, wo der Patch sie braucht, z. B. Mod Wheel → FILTER · CUTOFF

**MIDI-Controller (Drehregler und Fader)**

Drehregler und Fader eines MIDI-Controllers bewegen JASS in der Standalone-App (in einer DAW dort zuweisen).

- **Header-Auswahl** — **Auto** wählt das Profil nach dem Namen des MIDI-Eingangs (MiniLab 3, sonst Generic (GM)); oder von Hand wählen
- **MiniLab 3 Regler 1–7** — die Regler des markierten Moduls, von links nach rechts: Drehregler, Combos (Drehen schaltet ihre Einträge durch) und Schalter (deutlich nach rechts ist an, nach links aus); SET, BANK und KIT schalten sofort um; Step-Zellen werden übersprungen
- **SET per Regler** — ein gemapptes Piano-Set schaltet auch MODE, STRETCH, REL, ENVELOPE und OUTPUT um wie ein Mausklick, sobald der Regler ruht
- **BANK, SET** — Regler 1 in WAVETABLE und SAMPLER; die übrigen Regler rücken eine Stelle nach rechts (WAVETABLEs letzter Regler liegt auf Bank 2)
- **LEN** — an den Endlos-Reglern des MiniLab: ein kurzes Stück Drehung ist das nächste Vielfache von 8 (1, 8, 16 …), schnell gedreht springt es weiter; mit Shift in Einzelschritten
- **Nichts markiert** — Regler 1–7: Cutoff, Resonance, LFO 1 Rate, LFO 1 Depth, Chorus, Delay, Reverb
- **Modul markieren** — mit dem MiniLab-3-Profil: auf die Titelleiste oder einen seiner Regler klicken, oder Regler 8 nach rechts / links drehen für das nächste / vorige Modul; das markierte Modul hat einen weißen Rahmen, seine Regler tragen die Nummer ihres Drehreglers; ein ausgegrauter Regler hat keine und wird nicht bewegt
- **An / aus** — Hauptencoder drücken: schaltet das markierte Modul an oder aus
- **Markierung aufheben** — noch einmal auf die Titelleiste des markierten Moduls klicken; ein Preset laden oder RESET hebt sie ebenfalls auf
- **Bänke** — ein Modul mit mehr als 7 Reglern: Shift halten und Regler 8 nach rechts / links drehen für die nächste / vorige Bank; die Titelleiste zeigt sie, z. B. 2/3; MOD MATRIX: eine Bank pro Slot
- **Programme** — gleich im ARTURIA- und im DAW-Programm (Shift + Pad 3)
- **MiniLab 3 Fader** — MASTER VOL, TEMPO, A LVL, B LVL, egal welchen Layer du bearbeitest
- **Tempo fein** — Shift + Hauptencoder bewegt TEMPO um 1 BPM pro Raste
- **Stop** — Shift + Pad 5: stoppt STEP SEQ (beide Layer) und PERC, wie SPACE plus PERCs STOP; beendet auch eine Step-Aufnahme und PERCs Live-Aufnahme
- **Play** — Shift + Pad 6: PERC startet auf Step 1, jeder eingeschaltete STEP SEQ startet wieder auf seinem letzten Grundton; ein STEP SEQ, der noch keinen hatte, wartet auf eine Taste
- **Record, PERC markiert** — Shift + Pad 7: Live-Aufnahme von den Pads (siehe PERC); nochmal drücken beendet sie, PERC läuft weiter
- **Record, sonst** — Shift + Pad 7: Step-Aufnahme im Layer des markierten STEP SEQ, bei einem anderen oder keinem markierten Modul im Layer, den du bearbeitest (A+B: A)
- **Step-Aufnahme** — beginnt auf Step 1 und stoppt die Wiedergabe wie Stop; noch einmal drücken oder Stop beendet sie, Play spielt sie ab; ist dieser STEP SEQ aus, passiert nichts
- **Tap** — Shift + Pad 8, nur im DAW-Programm: ein paarmal tippen, TEMPO folgt; nach 2 s Pause beginnt das Tippen neu
- **Pad-Programme** — Stop, Play und Record gehen im ARTURIA- und im DAW-Programm, Tap nur im DAW-Programm
- **Pads, Bank A** — spielen PERCs Spuren 1-8 (Kanal 10); siehe Hilfe zu PERC
- **Pads, Bank B** — Funktions-Pads, ihre Farbe zeigt den Zustand: B1 STEP SEQ A, B2 STEP SEQ B, B3 PERC; B4-B8 bleiben dunkel und tun nichts; nach Shift + Pad 3 steht das MiniLab wieder auf Bank A - erneut Bank B wählen (Shift + Pad 2), die Farben sind binnen einer Sekunde wieder da
- **Jeder Druck** — gestoppt (schwach weiß) → Aufnahme (rot) → spielt (blau) → gestoppt; ein ausgeschaltetes Modul bleibt dunkel, ein Druck tut nichts
- **STEP-SEQ-Pad** — Step-Aufnahme ab Step 1 in diesem Layer, der Rest spielt weiter; nächster Druck spielt die Figur auf ihrem letzten Grundton (oder dem, gegen den du geschrieben hast); nächster Druck stoppt diesen Layer
- **PERC-Pad** — Live-Aufnahme, das Muster läuft; nächster Druck beendet sie, PERC läuft weiter; nächster Druck stoppt PERC
- **Eine Aufnahme zur Zeit** — eine anderswo gestartete Aufnahme beendet die laufende: ein STEP SEQ steht dann gestoppt, PERC läuft weiter; ein Klick auf einen STEP-SEQ-Step startet ebenfalls die Step-Aufnahme, sein Pad wird rot
- **Farben** — nur Standalone; beim Schließen von JASS bekommen die Pads ihre eigenen Farben zurück
- **Pads spielen den Synth, Bank B trommelt, oder Shift + Pad tut nichts?** — du hast deine `MiniLab 3.json` oder `Generic (GM).json` bearbeitet, darum aktualisiert JASS sie nicht: Datei löschen, dann sind die neuen Einträge da
- **Keine Farben?** — außer einer bearbeiteten `MiniLab 3.json`: ein anderes Programm (MIDI Control Center, eine DAW) belegt den Ausgang des MiniLab; schließen, nach ein paar Sekunden leuchten die Pads
- **Generic (GM)** — CC 74 Cutoff, 71 Resonance, 73 Attack, 72 Release, 91 Reverb, 93 Chorus
- **Keine Sprünge** — ein Drehregler bewegt den Wert von dort, wo er steht, um so viel, wie du drehst; ein Fader bewegt ihn in seine Richtung, und beide kommen oben und unten gemeinsam an
- **Drehregler am Anschlag** — weiterdrehen: der Wert läuft weiter
- **Layer** — ein Regler bewegt den Layer, den du bearbeitest: A, B oder beide bei A+B
- **Dateien** — eine `.json` pro Controller in `%AppData%\JASS\Controllers`; dort `cc` und `param` ändern (MiniLab 3 Regler 1–7: `fallback`), Datei löschen holt beim nächsten Start die Werksfassung zurück; eine nie bearbeitete Werksdatei aktualisiert sich mit einem neuen JASS selbst, eine bearbeitete bleibt, wie sie ist
- **`"takeover"`** — pro Regler in der Datei: `"encoder"` für einen Endlos-Drehregler, `"scale"` für einen Fader (Standard), `"jump"` setzt die Stellung sofort; eine bearbeitete `MiniLab 3`-Datei von vor dieser Version hat keins, ihre Drehregler verhalten sich wie Fader, bis du sie löschst
