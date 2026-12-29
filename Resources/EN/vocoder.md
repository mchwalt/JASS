Records your voice as a sample. In this version VOCODER records only: the vocoder sound itself - a take that shapes the layer's tone - and LIVE follow.

- **REC** (title bar, JASS app only) — starts a take from the microphone; **REC** again ends it, 60 s at most. Time and level stand in the module.
- The take is saved as `Take 001`, `Take 002`, ... in `%AppData%\JASS\Samples\Vocoder` and is in the library at once: pick it in **SAMPLER › SET** under **Vocoder** and play it on the keys.
- Silence before the first sound is cut and the take is brought to full level. Trim the rest with the SAMPLER's START / END.
- The microphone is the device Windows has as its default recording device. It is open only while REC is lit.
- **No sound from the microphone:** set it as default input in Windows Settings › System › Sound, and allow desktop apps in Settings › Privacy & security › Microphone.
- Rename or delete takes in the Samples folder; JASS sees it after a restart.
- In a DAW the module has no REC: record in the JASS app, the takes are in the same library.
