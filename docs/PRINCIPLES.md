# JASS — Principles

The rules every change to JASS has to keep. They are the yardstick for pull
requests from outside (see [`CONTRIBUTING.md`](../CONTRIBUTING.md)) and for the
maintainer's own work. Each rule has an id (`P-…`) so a review can cite it.

A pull request that breaks a rule marked **fundamental** is declined, however
good the code is — unless an issue discussed it first and the maintainer
agreed to change the rule. The reasoning behind most rules is in
[`ARCHITECTURE.md`](ARCHITECTURE.md) §9 (AD-1…AD-16) and in
[`CHANGELOG.md`](../CHANGELOG.md).

Pull requests from outside get a mechanical check (`.github/pr-guard/`, check
`guard`): the fundamental paths, P-PROC-1/2/3, P-UI-1, P-STATE-4 and P-TEXT-1
(help in both languages). Everything else is judged by hand (`/pr-check`).

## 1. What JASS is (fundamental)

- **P-SCOPE-1** JASS is **bitimbral**: one instrument with two identical
  layers (A, B) in one rack, plus **one box** (PERC, drums) — AD-16, AD-15.
  Two timbres are the limit: no third layer, no further box, and no host
  inside JASS that loads other plug-ins. Music that needs more timbres is DAW
  tracks with several plug-in instances (AD-13).
- **P-SCOPE-1a** *JASS* names the standalone app and, for now, the VST3
  plug-in, which is the same whole instrument — both layers, PERC (AD-16). Splitting JASS into single-purpose plug-ins is roughly planned but
  not scheduled (first candidate: a drum machine from PERC); such plug-ins
  would carry a name that shows they come from JASS.
- **P-SCOPE-2** Ideas the maintainer has rejected for good stay out: voice
  humanize / drift, audio-rate formant FM, wave scraping (a whole sample as
  modulator). Reopening one needs an issue with
  new facts first. (Reviewed point by point on 2026-12-20: the sustain pedal
  left the list — both keyboards in use now take a pedal, Story 22.24; wave
  scraping was reopened as the SAMPLER as a CROSS MOD source, declined again
  after listening on 2026-12-22 — what was meant was the WAVETABLE as the CROSS
  MOD source, Story 21.14.)

## 2. The rack (fundamental)

- **P-RACK-1** One generic `ModuleFrame` renders every module from a
  declarative descriptor; a module is data (AD-1, AD-4). No hand-built module
  panels, no descriptor assembled outside `Source/Modules/`, no new control
  kinds outside the fixed vocabulary.
- **P-RACK-2** The Rack owns all placement: fixed proportional grid, rack-unit
  rows, size classes from one table, fixed design width, height fits the
  visible rack (AD-2, AD-10, AD-12). A module declares its size class, never
  its position or pixel size.
- **P-RACK-3** One knob size for the whole rack, one look-and-feel, one knob
  class (AD-3, AD-7).
- **P-RACK-4** Zones, their order and the default layout are data
  (`RackLayout.json` in AppData), not code. Which modules show by default must
  be changeable without a compiler.
- **P-RACK-5** In every module **AMP · PAN are the last two controls**. A new
  control goes before AMP (`bodyOrder`), even if controller knob numbers move.

## 3. Modules (fundamental)

- **P-MOD-1** Modules are closed objects; the app only parametrises them
  through their spec. Rack, layer and UI features work generically for every
  module from its spec — no code that reaches into one module's parameters
  from outside, no migration that maps one module's parameters onto another's.
- **P-MOD-2** Modules couple **only** through shared parameters (APVTS) —
  AD-9. The frame owns every parameter attachment (AD-6).
- **P-MOD-3** Adding or removing a module is one unit: spec, DSP, help (EN +
  DE), registry entry.
- **P-MOD-4** A module is **declared completely in its own files** under
  `Source/Modules/`: every control, its label, order and ring target, the
  title, size class, zone, default visibility, fold and pin behaviour, help
  id, and every rule that belongs to it (what greys out, what a pick
  switches, what reset restores). What a static declaration cannot hold - the
  parameter state, a component of its own, a service of the instrument - the
  module gets from the generic **module host** (`ModuleHost.h`) in its `bind`
  hook, or asks for through a **port** it declares itself. Every frame reaches
  the rack through `Modules::buildModuleDescriptor`. Key, MIDI and timer
  routing is instrument behaviour; it reaches a module through that module's
  port, never by the module's id. There is no exception to this rule: the
  rack is walked by `Modules::buildRack`, the selftest builds every module
  without the editor and holds it against what the rack gets, and the PR
  guard rejects a spec or bind header included outside `Source/Modules/`.
- **P-MOD-5** A module that shows, reads or writes a parameter of another
  module **declares** it (`foreign`, with the direction). Undeclared reach
  into another module is a breach of P-MOD-1.

## 4. Presets and state (fundamental)

- **P-STATE-1** The preset format is **append-only**: new keys only, a missing
  key means its default, nothing renamed in place (renames go through
  `legacyPersistKey`). Every preset ever saved must still load and sound the
  same.
- **P-STATE-2** Parameter registration order is frozen; new parameters are
  appended.
- **P-STATE-3** A parameter's default never changes to suit a new use case —
  missing ⇒ default would silently change old presets.
- **P-STATE-4** A format-version bump needs a migration that is gated on the
  file's version, and a check against reference presets.
- **P-STATE-5** Sequencer patterns are content, not parameters (AD-14).

## 5. Audio thread (fundamental)

- **P-RT-1** No allocation, no locks, no logging, no file or network I/O on the
  audio thread (ARCHITECTURE §3).
- **P-RT-2** UI ↔ audio handoff only through the documented atomics /
  lock-free stores.

## 6. Interaction

- **P-UI-1** No right-click / context menus as a feature surface. A function
  needs a visible control; right-click is reserved for edge and debug uses.
- **P-UI-2** A fixed read-out beats a tooltip that follows the cursor.
- **P-UI-3** Sound changes are measured, not guessed: a DSP change states what
  was measured and against which reference.

## 7. Text and help

- **P-TEXT-1** Every artefact in the repository is English: code comments,
  commit messages, PR title and description, `docs/`. Exceptions:
  `docs/Glossary.md` (German) and the in-app help, which ships in English and
  German with the same content.
- **P-TEXT-2** In-app help (`Resources/EN`, `Resources/DE`) is terse: two or
  three short paragraphs and bullets, written for a player at the instrument.
  One bullet or paragraph = one source line (the renderer is line-based).

## 8. Process

- **P-PROC-1** Commit messages and PR titles follow Conventional Commits
  (`fix(ui): …`, `feat(sampler): …`).
- **P-PROC-2** Every user-visible change has a `CHANGELOG.md` entry under
  `## [Unreleased]` that gives the reasoning, not only the what.
- **P-PROC-3** No AI attribution lines (`Co-Authored-By`, "Generated with") in
  commits or PRs.
- **P-PROC-4** Discuss in an issue before a pull request, larger ones above all.
- **P-PROC-5** JASS is AGPL-3.0. A contribution comes under the same licence;
  no code or assets under an incompatible licence, no samples without a licence
  that allows redistribution.
