Drehregler, Fader und Pads eines MIDI-Controllers spielen JASS in der Standalone-App; in einer DAW Drehregler und Fader dort zuweisen, Noten auf Kanal 10 trommeln weiter PERC. Geschrieben für das Arturia MiniLab 3; andere Keyboards siehe unten.

- **Zuerst einschalten** — das MiniLab vor dem Start von JASS einschalten: die Standalone-App öffnet MIDI-Eingänge nur beim Start

**Profil**

- **KEYS** (Titelleiste, neben Options; rechts davon die angeschlossenen Keyboards mit ihrem Layer) — eine Zeile pro MIDI-Eingang: sein Profil und sein Layer; ein neuer Eingang bekommt das Profil, dessen Name passt (MiniLab 3), sonst Generic (GM)
- **Layer** — die Regler eines folgenden Keyboards bewegen den Layer, den du bearbeitest: A, B oder beide bei A+B; ein Keyboard auf Always A / B bewegt seinen eigenen Layer
- **Display** — im DAW-Programm, nur Standalone: das markierte Modul (und seine Bank); beim Drehen eines Reglers oder Faders dessen Name und Wert, bei Drehregler und Fader mit Balken (eine Liste oder ein Schalter zeigt ihren Text); 1,5 s danach wieder das Modul

**Drehregler und Hauptencoder**

- **Regler 1–7** — die Regler des markierten Moduls, von links nach rechts: Drehregler, Combos (Drehen schaltet ihre Einträge durch) und Schalter (deutlich nach rechts ist an, nach links aus); SET, BANK und KIT schalten sofort um; Step-Zellen werden übersprungen
- **SET per Regler** — ein gemapptes Piano-Set schaltet auch MODE, STRETCH, REL, ENVELOPE und OUTPUT um wie ein Mausklick, sobald der Regler ruht
- **BANK, SET** — Regler 1 in WAVETABLE und SAMPLER; die übrigen Regler rücken eine Stelle nach rechts (WAVETABLEs letzter Regler liegt auf Bank 2)
- **LEN** — an den Endlos-Reglern des MiniLab: ein kurzes Stück Drehung ist das nächste Vielfache von 8 (1, 8, 16 …), schnell gedreht springt es weiter; mit Shift in Einzelschritten
- **Nichts markiert** — Regler 1–7: Cutoff, Resonance, LFO 1 Rate, LFO 1 Depth, Chorus, Delay, Reverb
- **Modul markieren** — mit dem MiniLab-3-Profil: auf die Titelleiste oder einen seiner Regler klicken, oder Regler 8 nach rechts / links drehen für das nächste / vorige Modul; das markierte Modul hat einen weißen Rahmen, seine Regler tragen die Nummer ihres Drehreglers; ein ausgegrauter Regler hat keine und wird nicht bewegt
- **Markierung aufheben** — noch einmal auf die Titelleiste des markierten Moduls klicken; ein Preset laden oder RESET hebt sie ebenfalls auf
- **Bänke** — ein Modul mit mehr als 7 Reglern: Shift halten und Regler 8 nach rechts / links drehen für die nächste / vorige Bank; die Titelleiste zeigt sie, z. B. 2/3; MOD MATRIX: eine Bank pro Slot
- **An / aus** — Hauptencoder drücken: schaltet das markierte Modul an oder aus
- **Tempo fein** — Shift + Hauptencoder bewegt TEMPO um 1 BPM pro Raste
- **Keine Sprünge** — ein Drehregler bewegt den Wert von dort, wo er steht, um so viel, wie du drehst
- **Drehregler am Anschlag** — weiterdrehen: der Wert läuft weiter
- **Programme** — Drehregler, Fader und Encoder wirken gleich im ARTURIA- und im DAW-Programm (Shift + Pad 3)

**Fader**

- **Fader 1–4** — MASTER VOL, TEMPO, A LVL, B LVL, egal welchen Layer du bearbeitest
- **Keine Sprünge** — ein Fader bewegt den Wert in seine Richtung, und Wert und Fader kommen oben und unten gemeinsam an
- **Pitch- und Mod-Strip** — Bend und Mod Wheel; siehe Hilfe zu KEYBOARD

**Pads, Bank A**

- **Drums** — Pads 1–8 spielen PERCs Spuren 1–8 (Kanal 10); ein Schlag wählt seine Spur; siehe Hilfe zu PERC
- **Anschlag** — wie fest du schlägst, so laut ist der Schlag
- **Anschlagkurve, Pad-Empfindlichkeit** — im MIDI Control Center von Arturia einstellen; JASS vorher schließen, sonst erreicht es das MiniLab nicht
- **Wirbel** — ein gehaltenes Pad fester drücken: der Schlag wiederholt sich im Schrittabstand, je fester, desto lauter; loslassen oder nachlassen beendet ihn
- **Live-Aufnahme** — Shift + Pad 7 bei markiertem PERC, oder PERCs REC: jeder Schlag landet auf dem nächsten Step, Durchlauf für Durchlauf

**Pads, Bank B**

- **Funktions-Pads** — ihre Farbe zeigt den Zustand: B1 STEP SEQ A, B2 STEP SEQ B, B3 PERC; B4–B8 bleiben dunkel und tun nichts
- **Jeder Druck** — gestoppt (schwach weiß) → Aufnahme (rot) → spielt (blau) → gestoppt; ein ausgeschaltetes Modul bleibt dunkel, ein Druck tut nichts
- **STEP-SEQ-Pad** — Step-Aufnahme ab Step 1 in diesem Layer, der Rest spielt weiter; nächster Druck spielt die Figur auf ihrem letzten Grundton (oder dem, gegen den du geschrieben hast); nächster Druck stoppt diesen Layer
- **PERC-Pad** — Live-Aufnahme, das Muster läuft; nächster Druck beendet sie, PERC läuft weiter; nächster Druck stoppt PERC
- **Eine Aufnahme zur Zeit** — eine anderswo gestartete Aufnahme beendet die laufende: ein STEP SEQ steht dann gestoppt, PERC läuft weiter; ein Klick auf einen STEP-SEQ-Step startet ebenfalls die Step-Aufnahme, sein Pad wird rot
- **Zurück auf Bank A** — nach einem Programmwechsel (Shift + Pad 3) steht das MiniLab wieder auf Bank A; erneut Bank B wählen (Shift + Pad 2), die Farben sind binnen einer Sekunde wieder da
- **Farben** — nur Standalone; beim Schließen von JASS bekommen die Pads ihre eigenen Farben zurück
- **Keine Farben?** — ein anderes Programm (MIDI Control Center, eine DAW) belegt den Ausgang des MiniLab; schließen, nach ein paar Sekunden leuchten die Pads

**Shift + Pads**

- **Stop** — Shift + Pad 5: stoppt STEP SEQ (beide Layer) und PERC, wie SPACE plus PERCs STOP; beendet auch eine Step-Aufnahme und PERCs Live-Aufnahme
- **Play** — Shift + Pad 6: PERC startet auf Step 1, jeder eingeschaltete STEP SEQ startet wieder auf seinem letzten Grundton; ein STEP SEQ, der noch keinen hatte, wartet auf eine Taste
- **Record, PERC markiert** — Shift + Pad 7: Live-Aufnahme von den Pads (siehe PERC); nochmal drücken beendet sie, PERC läuft weiter
- **Record, sonst** — Shift + Pad 7: Step-Aufnahme im Layer des markierten STEP SEQ, bei einem anderen oder keinem markierten Modul im Layer, den du bearbeitest (A+B: A)
- **Step-Aufnahme** — beginnt auf Step 1 und stoppt die Wiedergabe wie Stop; noch einmal drücken oder Stop beendet sie, Play spielt sie ab; ist dieser STEP SEQ aus, passiert nichts
- **Tap** — Shift + Pad 8, nur im DAW-Programm: ein paarmal tippen, TEMPO folgt; nach 2 s Pause beginnt das Tippen neu
- **Programme** — Stop, Play und Record gehen im ARTURIA- und im DAW-Programm, Tap nur im DAW-Programm

**Mehrere Keyboards (KEYS)**

- **Einmal einrichten** — KEYS in der Titelleiste: pro Eingang ein Profil (oder No profile) und ein Layer; Änderungen wirken sofort und bleiben gespeichert
- **Nur den Haupt-Port einschalten** — in Options > Audio/MIDI Settings den Haupt-MIDI-Port jedes Keyboards einschalten (MPK mini: 'MIDI Port'), nicht seine DAW- oder Plug-in-Ports
- **Follows A / B / SPLIT** — das Keyboard spielt wie das Hauptkeyboard
- **Always A / Always B** — seine Tasten spielen diesen Layer an jeder Stelle, mit und ohne SPLIT, wie ein zweites Manual; dieser Layer läuft dann immer
- **Bend, Mod** — bewegen nur die Layer, die dieses Keyboard spielt
- **Drehregler** — ein Keyboard mit festem Layer bewegt diesen Layer, auch den Zwilling des markierten Moduls dort; ein Modul ohne Zwilling bewegt es nicht
- **HOLD** — mit einem Keyboard auf festem Layer hat HOLD zwei Seiten: B links (Enter), A rechts (Shift+Enter); siehe Hilfe von KEYBOARD
- **Pads, Transport, Shift** — Pads und Stop / Play / Record / Tap von jedem Keyboard wirken auf dasselbe PERC und denselben STEP SEQ; Shift gehört zu seinem Keyboard
- **No profile** — seine Noten auf Kanal 10 sind Tasten, seine Drehregler tun nichts
- **Nicht verbunden** — die Zeile bleibt grau; Remove löscht sie
- **Erkannt am Port-Namen** — eine andere USB-Buchse kann dem Keyboard einen neuen Namen geben und damit eine neue Zeile: diese einrichten und die alte mit Remove löschen
- **Mehr als 8 Eingänge** — die übrigen folgen A / B / SPLIT ohne Profil

**Andere Keyboards**

- **Generic (GM)** — CC 74 Cutoff, 71 Resonance, 73 Attack, 72 Release, 91 Reverb, 93 Chorus
- **Beide Pad-Bänke** — die Noten 36-51 auf Kanal 10 trommeln PERC aus beiden Bänken; Funktions-Pads auf Bank B gibt es nur am MiniLab 3
- **Drum-Pads** — Noten auf Kanal 10 spielen die PERC-Spur, deren NOTE sie sind (`"padMap": "note"`): ein GM-Snare-Pad (38) spielt die Snare-Spur

**Dateien**

- **Wo** — eine `.json` pro Controller in `%AppData%\JASS\Controllers`; dort `cc` und `param` ändern (MiniLab 3 Regler 1–7: `fallback`)
- **Updates** — eine nie bearbeitete Werksdatei aktualisiert sich mit einem neuen JASS selbst; eine bearbeitete bleibt, wie sie ist; Datei löschen holt beim nächsten Start die Werksfassung zurück
- **Eigene Änderungen behalten und trotzdem Updates** — deine Kopie unter anderem Dateinamen mit anderem `"name"` darin speichern; die Werksdatei kommt zurück und aktualisiert sich selbst
- **`"takeover"`** — pro Regler in der Datei: `"encoder"` für einen Endlos-Drehregler, `"scale"` für einen Fader (Standard), `"jump"` setzt die Stellung sofort; eine bearbeitete `MiniLab 3`-Datei von vor dieser Version hat keins, ihre Drehregler verhalten sich wie Fader, bis du sie löschst
- **Pads spielen den Synth, Bank B trommelt, oder Shift + Pad tut nichts?** — du hast deine `MiniLab 3.json` oder `Generic (GM).json` bearbeitet, darum aktualisiert JASS sie nicht: Datei löschen, dann sind die neuen Einträge da; eine bearbeitete `MiniLab 3.json` kann auch die Pads dunkel lassen
