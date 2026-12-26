Drehregler, Fader und Pads eines MIDI-Controllers spielen JASS in der Standalone-App; in einer DAW Drehregler und Fader dort zuweisen, Noten auf Kanal 10 trommeln weiter PERC. Geschrieben für das Arturia MiniLab 3; das MPK Mini IV und andere Keyboards siehe unten.

- **Jederzeit anschließen** — ein Keyboard (MiniLab, MPK) lässt sich bei laufender JASS anschließen: seinen Port in Options > Audio/MIDI Settings anhaken

**Profil**

- **KEYS** (Titelleiste, neben Options; rechts davon die angeschlossenen Keyboards mit ihrem Layer) — eine Zeile pro MIDI-Eingang: sein Profil und sein Layer; ein neuer Eingang bekommt das Profil, dessen Name passt (MiniLab 3, MPK Mini IV), sonst Generic (GM)
- **Layer** — die Regler eines folgenden Keyboards bewegen den Layer, den du bearbeitest: A, B oder beide bei A+B; ein Keyboard auf Always A / B bewegt seinen eigenen Layer
- **Display** — im DAW-Programm, nur Standalone: das markierte Modul (und seine Bank); beim Drehen eines Reglers oder Faders dessen Name und Wert, bei Drehregler und Fader mit Balken (eine Liste oder ein Schalter zeigt ihren Text); 1,5 s danach wieder das Modul

**Drehregler und Hauptencoder**

- **Regler 1–7** — die Regler des markierten Moduls, von links nach rechts: Drehregler, Combos (Drehen schaltet ihre Einträge durch) und Schalter (deutlich nach rechts ist an, nach links aus); SET, BANK und KIT schalten sofort um; Step-Zellen werden übersprungen
- **SET per Regler** — ein gemapptes Piano-Set schaltet auch MODE, STRETCH, REL, ENVELOPE und OUTPUT um wie ein Mausklick, sobald der Regler ruht
- **BANK, SET** — Regler 1 in WAVETABLE und SAMPLER; die übrigen Regler rücken eine Stelle nach rechts (WAVETABLEs letzter Regler liegt auf Bank 2)
- **LEN** — an den Endlos-Reglern des MiniLab: ein kurzes Stück Drehung ist das nächste Vielfache von 8 (1, 8, 16 …), schnell gedreht springt es weiter; mit Shift in Einzelschritten
- **Nichts markiert** — Regler 1–7: Cutoff, Resonance, LFO 1 Rate, LFO 1 Depth, Chorus, Delay, Reverb; ebenso, solange das markierte Modul in seinem eigenen Layer ausgeblendet ist (ein B-Modul, das nur die Ansicht A verbirgt, bleibt markiert); die Markierungen bleiben über einen Neustart erhalten
- **Modul markieren** — mit dem MiniLab-3-Profil: auf die Titelleiste oder einen seiner Regler klicken, oder Regler 8 nach rechts / links drehen für das nächste / vorige Modul; das markierte Modul hat einen Rahmen in der Farbe seines Layers (A cyan, B violett), seine Regler tragen die Nummer ihres Drehreglers; ein ausgegrauter Regler hat keine und wird nicht bewegt
- **Markierung aufheben** — noch einmal auf die Titelleiste des markierten Moduls klicken (nur die Markierung dieses Layers); ein Preset laden oder RESET hebt beide Layer auf
- **Bänke** — ein Modul mit mehr als 7 Reglern: Shift halten und Regler 8 nach rechts / links drehen für die nächste / vorige Bank; die Titelleiste zeigt sie, z. B. A 2/3; MOD MATRIX: eine Bank pro Slot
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

- **Funktions-Pads** — je eine Funktion: B1 STEP SEQ A REC, B2 STEP SEQ B REC, B3 PERC REC, B4 PERC STOP, B5 PERC PLAY; B6–B8 bleiben dunkel und tun nichts
- **Lichter, B1 / B2** — was die Figur tut: dunkel = aus, schwach weiß = steht, rot = Aufnahme, blau = spielt
- **Lichter, B3–B5** — eines leuchtet, das von PERCs Zustand: B3 rot = Aufnahme, B4 weiß = gestoppt, B5 blau = spielt; PERC aus: alle drei dunkel
- **STEP SEQ REC (B1 / B2)** — Step-Aufnahme ab Step 1 in diesem Layer, der Rest spielt weiter; die Ansicht wechselt auf diesen Layer, ein ausgeblendeter oder ausgeschalteter STEP SEQ wird eingeblendet und eingeschaltet
- **STEP SEQ REC nochmal** — die Aufnahme endet und die Figur spielt auf ihrem letzten Grundton (oder dem, gegen den du geschrieben hast); ein Druck, während sie spielt, stoppt sie und nimmt auf
- **Eine Figur stoppen** — das tut kein Pad: Stop eines Keyboards auf Always A / B stoppt die Figur seines Layers; jedes andere Stop und SPACE stoppen beide
- **PERC REC (B3)** — Live-Aufnahme, das Muster läuft; ein ausgeblendetes oder ausgeschaltetes PERC wird eingeblendet und eingeschaltet; nochmal drücken: die Aufnahme endet, PERC läuft weiter
- **PERC STOP (B4)** — stoppt das Muster und beendet eine Aufnahme; ein ausgeschaltetes PERC bleibt aus
- **PERC PLAY (B5)** — das Muster spielt ab Step 1; ein ausgeblendetes oder ausgeschaltetes PERC wird eingeblendet und eingeschaltet; eine Aufnahme endet und PERC läuft weiter; während es spielt: nichts
- **PERC gestartet, während eine Figur läuft** — die Drums setzen auf dem nächsten Schritt der Figur ein, und die Figur beginnt dort mit ihnen neu
- **Pad 5 mit und ohne Shift** — Pad 5 der Bank B ist PERC PLAY; Shift + Pad 5 ist Stop für alles (unten)
- **Eine Aufnahme zur Zeit** — eine anderswo gestartete Aufnahme beendet die laufende: ein STEP SEQ steht dann gestoppt, PERC läuft weiter; ein Klick auf einen STEP-SEQ-Step startet ebenfalls die Step-Aufnahme, sein Pad wird rot
- **Zurück auf Bank A** — nach einem Programmwechsel (Shift + Pad 3) steht das MiniLab wieder auf Bank A; erneut Bank B wählen (Shift + Pad 2), die Farben sind binnen einer Sekunde wieder da
- **Farben** — nur Standalone; beim Schließen von JASS bekommen die Pads ihre eigenen Farben zurück
- **Keine Farben?** — ein anderes Programm (MIDI Control Center, eine DAW) belegt den Ausgang des MiniLab; schließen, nach ein paar Sekunden leuchten die Pads

**Shift + Pads**

- **Stop** — Shift + Pad 5: stoppt STEP SEQ (beide Layer) und PERC, wie SPACE plus PERCs STOP; beendet auch eine Step-Aufnahme und PERCs Live-Aufnahme
- **Play** — Shift + Pad 6: PERC startet auf Step 1, jeder eingeschaltete STEP SEQ startet wieder auf seinem letzten Grundton; ein STEP SEQ, der noch keinen hatte, wartet auf eine Taste
- **Stop / Play, Keyboard auf Always A oder B** — nur der STEP SEQ dieses Layers: Stop stoppt seine Figur und beendet seine Step-Aufnahme, Play startet sie auf ihrem letzten Grundton (eine Figur, die noch nie lief: auf dem Ton, gegen den sie geschrieben wurde); der andere Layer und PERC laufen weiter
- **Drums bei zwei Keyboards auf Always A / B** — dann erreicht keine Transport-Taste PERC: die Pads B4 / B5 (PERC STOP / PLAY) oder PERCs STOP nehmen
- **Record, PERC markiert (im Layer dieses Keyboards)** — Shift + Pad 7: Live-Aufnahme von den Pads (siehe PERC); nochmal drücken beendet sie, PERC läuft weiter
- **Record, sonst** — Shift + Pad 7: Step-Aufnahme im STEP SEQ des Layers dieses Keyboards (Always A / B, sonst der Layer, den du bearbeitest; A+B: A); die Ansicht wechselt auf diesen Layer
- **Step-Aufnahme** — beginnt auf Step 1 und stoppt die Wiedergabe wie Stop (Keyboard auf Always A oder B: nur die Figur dieses Layers, PERC läuft weiter); noch einmal drücken oder Stop beendet sie, Play spielt sie ab (eine erste Figur, Keyboard nicht auf Always A / B: eine Taste spielen); ein ausgeblendeter oder ausgeschalteter STEP SEQ wird eingeblendet und eingeschaltet (sein ARPEGGIATOR geht aus)
- **Tap** — Shift + Pad 8, nur im DAW-Programm: ein paarmal tippen, TEMPO folgt; nach 2 s Pause beginnt das Tippen neu
- **Sofort wieder da** — eine Figur, die Play, STOP/PLAY oder ihr Pad bei laufendem PERC zurückholt, setzt innerhalb eines Schritts ein, auf dem Schritt, auf dem die Drums gerade sind, nicht auf ihrem ersten; eine mit einer Taste gestartete Figur beginnt mit ihrem ersten Schritt auf der nächsten Eins der Drums
- **Programme** — Stop, Play und Record gehen im ARTURIA- und im DAW-Programm, Tap nur im DAW-Programm

**Mehrere Keyboards (KEYS)**

- **Einmal einrichten** — KEYS in der Titelleiste: pro Eingang ein Profil (oder No profile) und ein Layer; Änderungen wirken sofort und bleiben gespeichert
- **Den Haupt-Port einschalten** — in Options > Audio/MIDI Settings den Haupt-MIDI-Port jedes Keyboards einschalten, nicht seine DAW- oder Plug-in-Ports; MPK Mini IV: seinen MIDI-Port und seinen DAW-Port (siehe unten)
- **Follows A / B / SPLIT** — das Keyboard spielt wie das Hauptkeyboard
- **Always A / Always B** — seine Tasten spielen diesen Layer an jeder Stelle, mit und ohne SPLIT, wie ein zweites Manual; dieser Layer läuft dann immer
- **Bend, Mod** — bewegen nur die Layer, die dieses Keyboard spielt
- **Haltepedal** — an einem Keyboard eingesteckt, hält es die Töne dieses Keyboards und die des Arpeggios, bis du es loslässt; nach einer Panik oder einem Preset-Laden neu treten; hält es losgelassen statt getreten: seine Polarität am Keyboard umkehren — MiniLab 3 im MIDI Control Center (Device Settings → Pedal → Polarity), MPK Mini IV in seinem globalen Menü (Sust: Norm / Inv)
- **Drehregler** — ein Keyboard mit festem Layer bewegt diesen Layer, auch den Zwilling des markierten Moduls dort; ein Modul ohne Zwilling (LAYERS, MASTER, PERC) ist für jedes Keyboard dasselbe und bewegt sich selbst
- **Eine Markierung pro Layer** — A und B behalten je ihr eigenes markiertes Modul; Regler, Regler 8, Shift + Regler 8, Encoder-Druck, Record und Display eines Keyboards nutzen die Markierung seines Layers (Always A / B, sonst der Layer, den du bearbeitest; A+B: A)
- **Zwei Rahmen** — Ansicht A+B zeigt beide Markierungen; Ansicht A oder B zeigt die des anderen Layers nur, solange ein Keyboard mit Profil auf diesem Layer steht; beide auf einem Modul: zwei Rahmen, A außen; die Farbe ist der Layer der Markierung, auch auf einem B-Modul in A+B
- **Erster Wechsel** — ein Layer, dessen Markierung nie gesetzt war, übernimmt beim ersten Gebrauch das Modul des anderen Layers; danach behält jeder Layer seine eigene
- **Klick** — markiert für den Layer, den du bearbeitest (A+B: A); in A+B markiert ein Klick auf ein B-Modul B, solange ein Keyboard mit Profil auf Always B steht; eine in Ansicht A gezeigte B-Markierung ändert nur ihr Keyboard
- **HOLD** — mit einem Keyboard auf festem Layer hat HOLD zwei Seiten: B links (Enter), A rechts (Shift+Enter); siehe Hilfe von KEYBOARD
- **Pads, Transport, Shift** — Pads und Tap von jedem Keyboard wirken auf dasselbe PERC und denselben STEP SEQ, Stop / Play / Record eines Keyboards auf Always A oder B auf den STEP SEQ seines Layers; Shift gehört zu seinem Keyboard (die zwei Ports des MPK Mini IV teilen sich eins)
- **No profile** — seine Noten auf Kanal 10 sind Tasten, seine Drehregler tun nichts
- **Nicht verbunden** — die Zeile bleibt grau; Remove löscht sie
- **Erkannt am Port-Namen** — eine andere USB-Buchse kann dem Keyboard einen neuen Namen geben und damit eine neue Zeile: diese einrichten und die alte mit Remove löschen
- **Mehr als 8 Eingänge** — die übrigen folgen A / B / SPLIT ohne Profil und ohne Haltepedal

**Akai MPK Mini IV**

- **Einrichten** — in Audio/MIDI Settings 'MPK mini IV MIDI Port' und 'MPK mini IV DAW Port' einschalten; Plugin- und Software-Control-Port aus lassen: sie wiederholen Pads und Regler
- **DAW-Modus** — solange sein DAW-Port an ist, schaltet JASS das MPK in den DAW-Modus und hält es dort; nach dem Beenden von JASS bleibt es im DAW-Modus
- **Nur der MIDI-Port an** — JASS lässt den Modus, wie er ist, und die Regler gehen nicht oder springen: beide Ports einschalten
- **Akai-Treiber nötig** — die Ports müssen '… MIDI Port' / '… DAW Port' heißen (Akais Windows-Treiber); ohne ihn (MIDIIN2 …) kein Display, kein DAW-Modus, Pads doppelt
- **KEYS** — beide Ports bekommen das Profil MPK Mini IV; beide Zeilen auf denselben Layer stellen: die Tasten spielen die Zeile des MIDI-Ports, Regler und Display folgen der des DAW-Ports; eine schon vorhandene Zeile behält ihr Profil: dort einmal MPK Mini IV wählen
- **Display** — das markierte Modul seines Layers und seine Bank; beim Drehen das Modul, der Name des Reglers und sein Wert, 1,5 s später wieder das Modul; langer Text läuft durch
- **Regler 1–7** — das markierte Modul, ohne Markierung wie beim MiniLab; endlos, der Wert wandert so weit, wie du drehst
- **Regler 8** — wie beim MiniLab: ein kurzes Stück nach rechts / links markiert das nächste / vorige Modul, beim letzten / ersten bleibt es stehen
- **Shift + Regler 8** — nächste / vorige Bank des markierten Moduls; nach der letzten kommt die erste
- **Pads** — Bank A spielt PERCs Spuren 1–8; Bank B Pads 1–5: STEP SEQ A REC, STEP SEQ B REC, PERC REC, PERC STOP, PERC PLAY wie beim MiniLab (ohne Farben); die Pad-Kopien des DAW-Ports werden ignoriert
- **Knöpfe** (DAW-Port) — SHIFT für Shift + Regler 8; STOP/PLAY stoppt, was läuft (eingeschaltetes PERC zählt, auch eine Aufnahme), sonst startet es - steht die Zeile des DAW-Ports auf Always A oder B, stoppt und startet es nur den STEP SEQ dieses Layers; RECORD wie Record oben; TAP TEMPO: ein paarmal tippen, TEMPO folgt; PLUS schaltet das markierte Modul an oder aus
- **Bearbeitete MPK Mini IV.json** — eine vor dieser Version bearbeitete bleibt, wie sie ist (PLUGIN-Modus, kein Display): löschen holt die neue

**Andere Keyboards**

- **Generic (GM)** — CC 74 Cutoff, 71 Resonance, 73 Attack, 72 Release, 91 Reverb, 93 Chorus
- **Beide Pad-Bänke** — die Noten 36-51 auf Kanal 10 trommeln PERC aus beiden Bänken; Funktions-Pads auf Bank B gibt es nur am MiniLab 3 und am MPK Mini IV
- **Drum-Pads** — Noten auf Kanal 10 spielen die PERC-Spur, deren NOTE sie sind (`"padMap": "note"`): ein GM-Snare-Pad (38) spielt die Snare-Spur

**Dateien**

- **Wo** — eine `.json` pro Controller in `%AppData%\JASS\Controllers`; dort `cc` und `param` ändern (MiniLab 3 Regler 1–7: `fallback`)
- **Updates** — eine nie bearbeitete Werksdatei aktualisiert sich mit einem neuen JASS selbst; eine bearbeitete bleibt, wie sie ist; Datei löschen holt beim nächsten Start die Werksfassung zurück
- **Eigene Änderungen behalten und trotzdem Updates** — deine Kopie unter anderem Dateinamen mit anderem `"name"` darin speichern; die Werksdatei kommt zurück und aktualisiert sich selbst
- **`"takeover"`** — pro Regler in der Datei: `"encoder"` für einen Endlos-Drehregler, `"scale"` für einen Fader (Standard), `"jump"` setzt die Stellung sofort (bei einem `@select`-Eintrag: Schritte, der Anschlag markiert das letzte / erste Modul - kein Werksprofil nutzt es), `"relative"` für einen Regler, der Schritte sendet (MPK Mini IV); eine bearbeitete `MiniLab 3`-Datei von vor dieser Version hat keins, ihre Drehregler verhalten sich wie Fader, bis du sie löschst
- **Pads spielen den Synth, Bank B trommelt, oder Shift + Pad tut nichts?** — du hast deine `MiniLab 3.json` oder `Generic (GM).json` bearbeitet, darum aktualisiert JASS sie nicht: Datei löschen, dann sind die neuen Einträge da; eine bearbeitete `MiniLab 3.json` kann auch die Pads dunkel lassen
- **Pads B4 / B5 tun nichts?** — dein bearbeitetes Profil ist älter als sie: seine drei Pads sind jetzt REC-Pads (B3 leuchtet nur bei Aufnahme), PERC STOP / PLAY fehlen; Datei löschen oder `@percStop` / `@percPlay` auf den Noten 47 / 48 ergänzen
