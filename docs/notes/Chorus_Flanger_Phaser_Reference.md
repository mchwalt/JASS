# Chorus, flanger, phaser - reference figures

A working note for JASS's CHORUS and PHASER modules: what the three effects are, the figures a
build can be measured against, and what is still open here. The figures are taken from the article
linked below (noted by the maintainer, 2026-12-29) and are a summary in our own words - read the
article itself for the full text, its examples and its own sources.

Source: <https://www.lazi-akademie.de/wiki/audio-podcast/audio-technik/chorus-flanger-phaser/>
(Lazi Akademie wiki, German; read 2026-12-29).

## The three effects

| | Chorus | Flanger | Phaser |
|---|---|---|---|
| Built from | copies of the signal, each on a short modulated delay | one modulated delay, with feedback | a chain of all-pass stages, no delay line |
| Delay | about 15-35 ms | under about 20 ms, often 1-5 ms | - |
| LFO rate | 0.5-2 Hz | 0.1-5 Hz | 0.1-5 Hz |
| Voices / stages | 2-4 voices | - | 4, 6, 8 or 12 stages (analogue); many more in digital units |
| Feedback | normally none | a key control; some units invert it (hollower) | raises the regions between the notches |
| What is heard | width and warmth, the pitch moves, few notches | many evenly spaced notches: metallic, jet-like | few, unevenly spaced notches: softer, swirling |

- An LFO drives all three; RATE, DEPTH and the wet / dry mix are the shared controls.
- Chorus at 100 % wet is a vibrato, not a chorus: the dry signal belongs to the effect.
- Flanger and phaser notch deepest when wet and dry are equally loud.
- A stereo chorus offsets the LFO between left and right. Width made by inverting one output
  vanishes in mono - check the sum.
- Through-zero flanging delays the dry path too, so the modulated delay can pass it.

## Figures a render can be measured against

- **Flanger notches:** with a delay `t` the first notch lies at `1 / (2 t)` and the others at its
  odd multiples. 1 ms: 500, 1500, 2500 Hz. 0.5 ms: 1000, 3000, 5000 Hz.
- **Phaser notches:** `n` stages give `n / 2` notches (4 stages: 2, 8 stages: 4).
- The article gives no figures for depth, feedback amount or the stereo offset - those are design
  choices.

## Example settings named there

| Use | Effect | Setting |
|---|---|---|
| 80s clean guitar | chorus | 0.8 Hz, 2 voices |
| backing vocals | chorus | 0.6 Hz, very little depth |
| clavinet | phaser | 1.5 Hz, moderate resonance |
| supersaw pad | phaser | 0.3 Hz, 6 stages |
| drum bus, into a fill | flanger | 0.2 Hz, high feedback |

Classic devices it names: Roland Jazz Chorus / Boss CE-1, Shin-ei Uni-Vibe, Eventide Instant
Phaser and Instant Flanger, Maestro PS-1, MXR Phase 90, Electro-Harmonix Small Stone.

## Open in JASS

- **Not yet compared:** JASS's own delay ranges, rates and stage counts (`Source/DSP/Effects.cpp`,
  the CHORUS and PHASER specs) have not been held against the table above.
- **Known fault, waiting for a listening round:** CHORUS (type Chorus) and the PHASER's flanger
  interpolate with the two weights the wrong way round (found by the review of Story 21.18,
  2026-12-28). Mending it changes the sound of every preset that uses them. The flanger's notch
  rule above is the measure for before and after: render a noise through the flanger at a fixed
  delay and read the notch frequencies.
