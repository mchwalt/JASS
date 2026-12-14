# Blueprint - reference.wav, note C2

Generated from `blueprint.json` by `blueprint.py show` - edit the JSON, not this file.

The schema example of Story 19.5a. measurements.json beside it was measured on a synthetic note (a band-limited saw on C2 plus a sine an octave below, pseudo-stereo) - no reference audio in the repo. Lines: modules / params are the default build; each alternative replaces them in its own build.

## Frame

- modules stereo on; params `outputMode` Pseudo-Stereo

## Lines

### 1. low-sine (must)

a sine one octave below the played note, strongest partial

- **Confidence:** high
- **Measurements:**
  - `M3.subOctave`: `M3.subOctave.early` 3.923, `M3.subOctave.late` 3.921
- **Default:** modules sub on; params `subWave` Sine, `subOctave` -1 Oct, `subLevel` 0.6
- **Alternatives:**
  1. OSC 3 sine at -1 oct - modules osc3 on; params `osc3Wave` Sine, `osc3Freq` 130.81, `osc3Amp` 0.6
  2. SUB + OSC 3 - modules sub on, osc3 on; params `subWave` Sine, `subOctave` -1 Oct, `subLevel` 0.3, `osc3Wave` Sine, `osc3Freq` 130.81, `osc3Amp` 0.3

### 2. saw

a full harmonic series on the played note (saw-like: 2 x f0 at -6 dB re f0)

- **Confidence:** high
- **Measurements:**
  - `M3.octaveUp`: `M3.octaveUp.early` -6.018, `M3.octaveUp.late` -6.022
  - `M1.late.k2`: `M1.late.k2.dB` -3.921, `M1.late.k2.cents` 0.01582
  - `M1.late.k4`: `M1.late.k4.dB` -9.943, `M1.late.k4.cents` 0.006252
  - `M4.oddEnergy`: `M4.oddEnergy.early` -58.11, `M4.oddEnergy.early_357` -61.67, `M4.oddEnergy.late` -63.75, `M4.oddEnergy.late_357` -67.89
- **Default:** modules osc1 on; params `osc1Wave` Sawtooth, `osc1Freq` 261.63

### 3. width

decorrelated stereo: each partial combed between L and R (pseudo-stereo)

- **Confidence:** medium
- **Measurements:**
  - `M7.stereo`: `M7.stereo.combStd.early` 3.673, `M7.stereo.combRange.early` 10.75, `M7.stereo.combStd.late` 3.674, `M7.stereo.combRange.late` 10.75, `M7.stereo.correlation` 0.866, `M7.stereo.sideMidDb` -10.52, `M7.stereo.widthMotion` 0.01176
- **Default:** params `stereoTime` 12.0
- **Alternatives:**
  1. a shorter TIME - params `stereoTime` 6.0

## Open alternatives

| Line | Default or ... |
|---|---|
| low-sine | OSC 3 sine at -1 oct / SUB + OSC 3 |
| width | a shorter TIME |
