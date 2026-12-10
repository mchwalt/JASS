Die Bildschirm-Klaviatur zum Spielen von Noten per Maus oder Computer-Tastatur.

**88 Tasten, A0–C8** — der volle Klavierumfang, gleiches Schema wie ein Flügel oder ein 88er-Digitalpiano. MIDI-Eingang ist davon nicht begrenzt: Noten außerhalb des sichtbaren Bereichs klingen trotzdem.

- **HOLD** (Schalter in der Titelzeile, Standalone) — hält den zuletzt gespielten Ton oder Akkord (vorher C4) mit dem Klang des bearbeiteten Layers, solange dort ein Generator an ist; Tasten, die dazukommen, solange eine gedrückt ist, gehören zum Akkord (bis 8), eine Taste nach dem Loslassen aller beginnt einen neuen; **Enter** schaltet es ein und aus, die Leertaste (mit STRING an) schaltet es ein; eine Step-Vorschau oder eine startende STEP-SEQ-Figur schaltet es aus
- **HOLD B / HOLD A** (auf den Tasten, bei SPLIT an) — ein HOLD je Seite: **HOLD B** (links, **Enter**) hält die Tasten unterhalb des Splits auf Layer B, **HOLD A** (rechts, **Shift+Enter**, dasselbe wie das HOLD in der Titelzeile) die Tasten ab dem Split auf Layer A; jede Seite hält ihren eigenen Akkord (vorher: HOLD B eine Oktave unter dem Split, HOLD A C4), so bleibt links ein Akkord liegen, während du rechts frei spielst; SPLIT aus beendet HOLD B

Blende dieses Modul aus (über das **MODULES**-Menü oder das Customization-Panel), wenn du über eine externe MIDI-Tastatur spielst — Ausblenden behält alle Einstellungen, auch BEND A / BEND B, nur lassen sich die beiden dann nicht drehen.

**Computer-Tastatur**

Gespielt wird über die volle Breite der Buchstabentasten: die **Grundreihe** (`a s d f g h j k l ö ä #`) sind die weißen Tasten, die **obere Reihe** darüber (`w e t z u o p +`) die schwarzen — rund 2½ Oktaven.

- **↑ / ↓ Pfeiltaste** — verschiebt den gesamten Bereich eine Oktave hoch / runter
- **Leertaste** — Karplus-String erneut anzupfen
- **Enter** — HOLD ein / aus (bei SPLIT: HOLD B, links); **Shift+Enter** — bei SPLIT: HOLD A (rechts)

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
