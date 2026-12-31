Die Bewegungs-Schicht: Modulations-QUELLEN auf ein Ziel routen. Jede Zeile ist ein Routing — **SRC · MOD · PARAM · AMT** — bis zu 8 Zeilen. Mehrere Zeilen dürfen sich auf demselben Ziel STAPELN; ihre Beträge addieren sich.

Das Ziel wird in zwei Schritten gewählt: **MOD** = welches Modul, dann **PARAM** = welcher Parameter darin. So liest sich eine Zeile als „OSC 2 · FREQ" statt als abstrakter globaler Name. Die Listen SRC, MOD und PARAM sind A→Z sortiert; die PARAM-Liste passt sich dem gewählten Modul an, und jeder PARAM heißt genau wie der Knopf, den er steuert. Wählst du ein anderes MOD, bleibt der PARAM gleichen Namens stehen, wenn das neue Modul einen hat, sonst gilt dessen erster.

Die LFOs haben kein eigenes eingebautes Ziel — sie sind *reine* Matrix-Quellen, hier ist also der EINE Ort, an dem ein LFO geroutet wird.

## Quellen — jede braucht ihr Modul an

- **Chaos X / Chaos Y** — die Lorenz-Bahn des CHAOS-Moduls: nie wiederholend, nie zufällig. X und Y reiten dieselbe Bahn — zwei Routings driften gemeinsam, aber nicht gleich. Braucht **CHAOS** an; läuft frei, seine Ringe bewegen sich also auch ohne Note.
- **Envelope** — die ADSR-Kontur. Braucht das **ENVELOPE**-Modul an und eine klingende Note. Ideal als Filter-Hüllkurve: Envelope → FILTER · CUTOFF.
- **LFO 1–4** — zyklische Bewegung (Vibrato / Wah). Jeder braucht sein eigenes **LFO**-Modul an (LFO 2–4 sind standardmäßig ausgeblendet — über MODULES einblenden).
- **Mod Wheel** — das Mod-Rad oder der Mod-Strip einer MIDI-Tastatur (CC 1): unten 0, oben voll, für jede Note gleich. Es schiebt nur in eine Richtung: AMT rechts öffnet / erhöht, AMT links schließt / senkt. Gehört keinem Modul; ein Preset-Wechsel lässt es stehen, wo es steht. Der Hardware-Strip kommt nur in der Standalone-App an; das MOD-Rad im KEYBOARD wirkt auch in einer DAW.
- **Velocity** — wie fest du spielst (fest pro Note). Gehört keinem Modul — einfach unterschiedlich stark spielen.

## Ziel — erst MOD, dann PARAM

Praktisch jeder kontinuierliche Knopf jedes Moduls ist ein Ziel. Highlights:

- **OSC 1 / OSC 2 / OSC 3** — moduliert einen EINZELNEN Oszillator: FREQ · AMP · DETUNE · FB · VOICES · PAN · ROUND · DUAL · WIDTH. Ein Routing hier bewegt nur diesen einen Oszillator.
- **Alle OSC** — dieselben Parameter auf ALLE Oszillatoren gleichzeitig (klassisches globales Vibrato / Tremolo).
- **WAVETABLE** (POS · FREQ · AMP · VOICES · DETUNE), **SUB** (AMP), **NOISE** (AMP), **KARPLUS** (AMP · DAMP · STR), **PITCH ENV** (AMOUNT), **COMB** (TUNE · FB · DAMP · MIX), **FILTER** (CUTOFF · RESO · DRIVE), **FORMANT** (VOWEL · RESO · MIX), **WAVEFOLD** (DRIVE · SYM · MIX), **DISTORTION** (DRIVE · MIX), **BITCRUSH** (BITS · RATE · MIX), **CHORUS** (RATE · DEPTH · MIX), **PHASER** (RATE · DEPTH · FB · MIX), **DELAY** (TIME · FB · MIX), **REVERB** (ROOM · DAMP · MIX).
- **KARPLUS** bietet nur AMP · DAMP · STR — die Tonhöhe der Saite wird beim Anzupfen festgelegt, FREQ lässt sich während des Ausklingens also nicht modulieren.

### Master-Bus-Ziele (nur LFO, Chaos und Mod Wheel)

**STEREO** (WIDTH · TIME), **MASTER** (VOL · TEMPO) und **COMPRESSOR** (THRESH · RATIO · ATK · REL · GAIN) laufen einmalig auf dem fertigen Stereo-Mix, nicht pro Stimme. Sie lassen sich nur von **LFO**-, **Chaos**- und **Mod-Wheel**-Quellen treiben — Velocity und Envelope sind pro Note und haben am Master-Bus keinen Einzelwert, hier bewirken sie also nichts. **MASTER · VOL** = Master-Tremolo, **STEREO · WIDTH** = wanderndes Stereobild, und **MASTER · TEMPO** lässt die Tempo-Sync-BPM schwanken (driftende Sync-Delays/LFOs — „schwankende Beats").

Ein gewähltes MODUL (außer „Alle OSC") wird automatisch aktiviert — und ein per-OSC-Routing schaltet genau diesen Oszillator an — damit das Routing hörbar ist; die Zeile löschen (MOD = Off) nimmt ein von JASS selbst gesetztes Aktivieren wieder zurück. Nur solange die MOD MATRIX an ist: ausgeschaltet routet sie nichts und schaltet nichts ein.

- **AMT** — Stärke, bipolar: rechts addiert, links invertiert, Mitte (0) bewirkt nichts.
- **QUANT** — rastet den Pitch-Anteil dieser Zeile auf eine Skala (Chrom / Major / Minor / Penta). Off = gleitende Oktaven (Vibrato, Drift). Mit S&H oder Chaos auf einem FREQ-Ziel werden aus Stufen Melodien. Wirkt nur, wenn die Zeile FREQ, GRAIN PITCH oder COMB TUNE trifft; pro Zeile — ein glattes Vibrato kann neben einer gerasterten Melodie laufen.

Hinweis: gestufte Parameter (VOICES, BITCRUSH BITS/RATE) modulieren in ganzen Schritten — sie ändern sich hörbar stufenweise statt gleitend.

Tipp: *LFO 1 → OSC 2 · FREQ* routen für ein Vibrato nur auf dem zweiten Oszillator, während OSC 1 darunter absolut stabil bleibt.
