Haupt-Oszillator (Standard: die gespielte Tonhöhe).

- **WAVE** (Grund-Klangform) — Klangfarbe: Sawtooth (Sägezahn) = hell/schnarrend, Sine (Sinus) = rein, Square (Rechteck) = hohl, SuperSaw = sieben verstimmte Sägezähne (JP-8000-Trance-Lead / -Pad), Triangle (Dreieck) = weich.
- **ROUND** (weichere Ecken, wärmer) — rundet die Wellenform ab: 0 = aus, höher = wärmer; 1 ist immer noch ein Sägezahn, nur weich. Folgt der Tonhöhe, klingt also auf jeder Taste gleich; wirkt auch auf das, was dieser OSC in CROSS MOD schickt; FB wird nicht weicher. Bei Sinus ausgegraut.
- **FREQ** — Tonhöhe; ausgegraut, solange RATIO in CROSS MOD sie bestimmt.
- **VOICES** (gestapelte verstimmte Kopien, fetter) — stapelt verstimmte Unisono-Kopien für einen fetteren Klang. Bei SuperSaw ausgegraut: es sind immer sieben Sägezähne.
- **DETUNE** (leichte Verstimmung) — spreizt die Voices auf (breiter, chorus-artig). Bei SuperSaw: wie weit die sechs Seiten-Sägezähne von der Mitte wegdriften; klassisch um 0,5; ganz oben bis etwa zwei Halbtöne.
- **MIX** (nur SuperSaw) — mittlerer Sägezahn gegen die sechs Seiten-Sägezähne; 0,75 = Mitte so laut wie jeder Seiten-Sägezahn, höher = dichter.
- **FB** (Selbst-Rückkopplung, schärfer) — Self-FM-Rückkopplung; höher morpht Sinus → Sägezahn → kratzig-inharmonisch.
- **DUAL** (verstimmter Zwilling, breiter) — fügt eine zweite Kopie dieses OSC hinzu, DUAL Cent daneben (1 Cent = ein Hundertstel Halbton; 50 = ein Viertelton): 0 = aus; um 20 = eine langsame 3-Hz-Schwebung beim mittleren C. Wirkt auf jede Welle, auch auf SuperSaw.
- **WIDTH** (wie weit die Zwillinge auseinander stehen) — verteilt die beiden Kopien links und rechts um PAN: 0 = beide bei PAN, 1 = ganz links / ganz rechts. Wirkt nur mit DUAL über 0. In Mono / Pseudo-Stereo ausgegraut (dort werden die Kopien summiert). Nicht das WIDTH von STEREO.
- **AMP** (Lautstärke) — Pegel im Mix.

**WAVE (Titelzeile)** klappt das Wellenbild auf — zwei Perioden aus WAVE, ROUND, FB, VOICES, DETUNE und MIX, nur die Form, nicht der Pegel; LFO, CHAOS und Modulationsrad bewegen es, Hüllkurven und Anschlagstärke nicht.

Die SuperSaw allein ist mono, wie beim JP-8000. **DUAL** + **WIDTH** in STEREO Stereo-Pan machen jeden OSC breit, auch die SuperSaw; LFOs darauf (MOD MATRIX, OSC › DUAL / WIDTH) lassen das Klangbild atmen oder springen.
