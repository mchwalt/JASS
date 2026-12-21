Die Bildschirm-Klaviatur zum Spielen von Noten per Maus oder Computer-Tastatur. Sie zeigt die Tasten aller angeschlossenen Keyboards; Maus und Computer-Tastatur spielen wie ein Keyboard, das A / B / SPLIT folgt.

**88 Tasten, A0–C8** — der volle Klavierumfang, gleiches Schema wie ein Flügel oder ein 88er-Digitalpiano. MIDI-Eingang ist davon nicht begrenzt: Noten außerhalb des sichtbaren Bereichs klingen trotzdem.

- **HOLD** (Schalter in der Titelzeile, Standalone) — hält den zuletzt gespielten Ton oder Akkord (vorher C4) mit dem Klang des bearbeiteten Layers, solange dort ein Generator an ist; Tasten, die dazukommen, solange eine gedrückt ist, gehören zum Akkord (bis 8), eine Taste nach dem Loslassen aller beginnt einen neuen; **Enter** schaltet es ein und aus, die Leertaste (mit STRING an) schaltet es ein; eine Step-Vorschau oder eine startende STEP-SEQ-Figur schaltet es aus
- **HOLD B** (auf den Tasten, links, bei SPLIT an oder einem Keyboard mit festem Layer in KEYS; **Enter**) — hält die Tasten unterhalb des Splits und die eines Keyboards auf Always B auf Layer B; es endet, wenn keins von beiden mehr da ist
- **HOLD A** (auf den Tasten, rechts; **Shift+Enter**; das HOLD der Titelzeile) — das HOLD des Hauptkeyboards: bei SPLIT die Tasten ab dem Split und die eines Keyboards auf Always A auf Layer A, sonst auf dem bearbeiteten Layer
- **Zwei Akkorde** — jede Seite hält ihren eigenen: links bleibt ein Akkord liegen, rechts spielst du frei
- **Vor dem ersten Akkord** — HOLD B eine Oktave unter dem Split, ohne SPLIT C3; HOLD A C4
- **Haltepedal** (Standalone) — an einem MIDI-Keyboard einstecken: es hält die Töne dieses Keyboards und die des Arpeggios, bis du es loslässt; nie die Bildschirm- oder Computertasten; HOLD aus übergibt seinen Akkord dem Pedal; eine Step-Vorschau, eine startende Figur oder KEYBOARD aus beenden ihn trotzdem; nach einer Panik oder einem Preset-Laden neu treten

Blende dieses Modul aus (über das **MODULES**-Menü oder das Customization-Panel), wenn du über eine externe MIDI-Tastatur spielst — Ausblenden behält alle Einstellungen, auch BEND A / BEND B, nur lassen sich die beiden dann nicht drehen.

**Computer-Tastatur**

Gespielt wird über die volle Breite der Buchstabentasten: die **Grundreihe** (`a s d f g h j k l ö ä #`) sind die weißen Tasten, die **obere Reihe** darüber (`w e t z u o p +`) die schwarzen — rund 2½ Oktaven.

- **↑ / ↓ Pfeiltaste** — verschiebt den gesamten Bereich eine Oktave hoch / runter; einzige Ausnahme: solange der PERC-Ring zu sehen ist, bewegen sie ihn zwischen den Spuren
- **Leertaste** — Karplus-String erneut anzupfen; solange ein STEP-SEQ- oder PERC-Ring zu sehen ist: eine Pause
- **Enter** — HOLD ein / aus (bei zwei HOLD-Seiten: HOLD B, links); **Shift+Enter** — dann HOLD A (rechts); solange der STEP-SEQ-Ring zu sehen ist: Enter / Shift+Enter schalten den Schritt ein (ohne / mit Akzent), seine Vorschau beendet HOLD; solange der PERC-Ring zu sehen ist: ein Schlag (Shift: leise)

Die Klaviatur muss den Fokus haben, damit die Buchstabentasten klingen (holt ihn beim Start automatisch; einmal draufklicken, falls die Tasten nicht mehr reagieren).

**Akkorde**

Normale Tastaturen verschlucken manche Dreier-Kombinationen — der dritte Ton kommt nie an. Oktave verschieben oder über MIDI spielen; die Buchstabentasten senden zudem eine feste Anschlagstärke.

**Pitch-Bend und Mod-Wheel**

Die zwei Räder links der Tasten zeigen, wo Pitch- und Mod-Strip (oder -Rad) einer MIDI-Tastatur stehen, und lassen sich mit der Maus ziehen. Hardware-Strips kommen nur in der Standalone-App bei JASS an; die Räder auf dem Bildschirm wirken auch in einer DAW.

- **PITCH** — nach oben / unten ziehen biegt; springt beim Loslassen zur Mitte zurück; biegt gehaltene und sequenzierte Noten (ARP, STEP SEQ) gleichermaßen
- **MOD** — ziehen setzt das Mod Wheel; es bleibt, wo du es lässt
- **BEND A / BEND B** — Bend-Bereich je Layer in Halbtönen, nach oben wie nach unten: 0–24, Standard 2; 0 = kein Bend; jeder Regler bewegt nur seinen Layer, auch bei A+B
- **Nicht gebogen** — PERC, KARPLUS (die Tonhöhe steht mit dem Anzupfen fest), der HOLD-Ton und die Step-Vorschau
- **Mod-Strip** — die MOD-MATRIX-Quelle **Mod Wheel**: dorthin routen, wo der Patch sie braucht, z. B. Mod Wheel → FILTER · CUTOFF

**MIDI-Controller** — Drehregler, Fader und Pads eines MIDI-Controllers (MiniLab 3) haben eine eigene Hilfe: das **?** neben der Controller-Auswahl in der Kopfzeile (Standalone).
