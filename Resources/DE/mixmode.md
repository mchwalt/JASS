Koppelt eine Quelle und einen Oszillator für metallische / FM-Klänge (Frequenzmodulation). Modul aus = die Oszillatoren werden einfach addiert.

- **MODE** — Kopplungsart: *RingMod* multipliziert beide Signale (glockig, scheppernde Seitenbänder — zusätzliche Oberton-Frequenzen); *FM* lässt einen die Tonhöhe des anderen modulieren (obertonreich, kann aggressiv werden).
- **SRC** — der Modulator: OSC 1-3 oder der **WAVETABLE**.
- **DEST** — der Oszillator, auf den er wirkt (immer verschieden von SRC gehalten).
- **RATIO** — koppelt SRC an die Tonhöhe von DEST mal diese Zahl: auf jeder Taste derselbe Klang (hohe Werte können auf den obersten Tasten rau werden), und er folgt der FREQ von DEST. Die eigene FREQ der Quelle ist ausgegraut. *FREE* = die Quelle spielt ihre eigene FREQ: krumme Verhältnisse für Glocken, bei sehr hoher FREQ auch wilde Töne, die auf jeder Note anders klingen.

FM hört man am deutlichsten auf einem **Sinus** als DEST. Ein Sägezahn hat schon alle Obertöne, FM auf gleicher Tonhöhe färbt ihn nur um: RATIO auf 2 oder mehr stellen, die FREQ der Quelle gegen die Taste verstimmen (RATIO auf FREE) oder RingMod nehmen.

Mit **OSC 1** als SRC und gesetztem RATIO folgt SUB weiter der ausgegrauten FREQ von OSC 1. SUB stimmen: RATIO auf FREE, FREQ von OSC 1 einstellen, RATIO wieder setzen.

SRC **WAVETABLE**: er klingt nicht mehr trocken mit, sein PAN wirkt nicht.

- Sein **AMP** bestimmt die Tiefe, seine **FREQ** das FM-Verhältnis (bei RATIO FREE), seine **BANK** und **POS** die Klangfarbe — POS von Hand, per LFO oder MOD MATRIX bewegen.
- RingMod mit stummem Wavetable (AMP 0 oder Modul aus) macht DEST stumm.
- Die Wahl schaltet den WAVETABLE ein; WAVETABLE aus schaltet CROSS MOD aus — auch wenn die letzte MOD-MATRIX-Route entfernt wird, die ihn eingeschaltet hatte. Ausweg: den WAVETABLE vorher von Hand einschalten.
