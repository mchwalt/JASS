Koppelt eine Quelle und einen Oszillator für metallische / FM-Klänge (Frequenzmodulation). Modul aus = die Oszillatoren werden einfach addiert.

- **MODE** — Kopplungsart: *RingMod* multipliziert beide Signale (glockig, scheppernde Seitenbänder — zusätzliche Oberton-Frequenzen); *FM* lässt einen die Tonhöhe des anderen modulieren (obertonreich, kann aggressiv werden).
- **SRC** — der Modulator: OSC 1-3 oder der **WAVETABLE**.
- **DEST** — der Oszillator, auf den er wirkt (immer verschieden von SRC gehalten).

SRC **WAVETABLE**: er klingt nicht mehr trocken mit, sein PAN wirkt nicht.

- Sein **AMP** bestimmt die Tiefe, seine **FREQ** das FM-Verhältnis, seine **POS** die Klangfarbe — POS von Hand, per LFO oder MOD MATRIX bewegen.
- RingMod mit stummem Wavetable (AMP 0 oder Modul aus) macht DEST stumm.
- Die Wahl schaltet den WAVETABLE ein; WAVETABLE aus schaltet CROSS MOD aus — auch wenn die letzte MOD-MATRIX-Route entfernt wird, die ihn eingeschaltet hatte. Ausweg: den WAVETABLE vorher von Hand einschalten.
