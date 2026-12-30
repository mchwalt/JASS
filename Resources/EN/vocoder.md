A recording - the word - shapes the layer's sound: the layer speaks it on the note you play. The microphone while you play (LIVE) follows.

- **SET** — the word: any set of the library, your takes under **Vocoder**. **(no set)** leaves the sound as it is.
- **BANDS** — 8, 16 or 24 bands. More bands: clearer words. Fewer: rougher, more machine.
- **SPEED** — the word's tempo: 2 is twice as fast, 0.5 half. The pitch stays the note you play.
- **SMOOTH** — how fast a band falls, in ms. Short: every sound of the word stands apart. Long: they run into each other.
- **LOOP** — the word repeats while a key is held. Off: it is spoken once, then the layer is silent until the next key.
- **MIX** — the vocoded sound against the layer's own.
- The word starts with a key played while no other is held; keys played onto a held one go on in it. Once it has ended, any key starts it again. ARP and STEP SEQ start it with their first note.
- The word runs at its own speed, whatever the key. One held note is the robot voice; a chord is a choir.
- Give it a bright sound: a saw, FILTER open. What the layer does not hold, the word cannot shape.
- **REC** (title bar, JASS app only) — starts a take from the microphone; **REC** again ends it, 60 s at most. Time and level stand in the module.
- The take is saved as `Take 001`, `Take 002`, ... in `%AppData%\JASS\Samples\Vocoder` and is in the library at once: pick it in **SET**, or in **SAMPLER › SET** under **Vocoder** to play it on the keys.
- Silence before the first sound is cut and the take is brought to full level. Trim the rest with the SAMPLER's START / END.
- The microphone is the device Windows has as its default recording device. It is open only while REC is lit.
- **No sound from the microphone:** set it as default input in Windows Settings › System › Sound, and allow desktop apps in Settings › Privacy & security › Microphone.
- Rename or delete takes in the Samples folder; JASS sees it after a restart.
- In a DAW the module has no REC: record in the JASS app, the takes are in the same library.
