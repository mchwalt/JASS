# Contributing to JASS

Thanks for your interest! A few honest words about how this project works, so
nobody wastes an evening.

## This is a solo project

JASS is designed, built and ear-tested by one maintainer, at a deliberate pace
and with strong opinions about its architecture (see
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) and the reasoning-per-change in
[`CHANGELOG.md`](CHANGELOG.md)).

**Please open an issue to discuss before writing a pull request.** Unsolicited
PRs — especially larger ones — are likely to be declined, not because they are
bad, but because every merged line has to fit the existing contracts (preset
format is append-only, parameter registration order is frozen, UI follows the
module-spec system) and the maintainer has to be able to carry it afterwards.

Those contracts are written down in [`docs/PRINCIPLES.md`](docs/PRINCIPLES.md),
each rule with an id (`P-RACK-1`, `P-STATE-1`, …). **A pull request that
breaks a rule marked fundamental is declined, unless an issue agreed to it
first.** A pull request from a fork gets an automatic check (`guard`) that
flags, with the rule id: files on the fundamental list, a title that is not
Conventional Commits, a missing CHANGELOG entry, AI attribution lines, new
popup / right-click menus, a preset-format bump without a migration, and help
pages in only one language. It is information for both sides; the maintainer
decides. On your first pull request the check waits until the maintainer
clicks "Approve and run".

## Bug reports are very welcome

The most useful report contains:

- the **release version** (title bar / release tag) and your **OS**,
- **standalone or VST3** (VST3 is experimental — say which host),
- steps to reproduce, expected vs. actual,
- if sound-related: the **preset** (`.jass` file) that shows it.

English or German — both fine. / Deutsch ist ebenso willkommen.

## What "tested" means here

The selftest (`JASS_Render --selftest` and the Python selftests) checks the
logic and runs on GitHub for every push to `develop` and every PR; sound and
look are still accepted by ear and eye, against measured references. Keep that
in mind when proposing changes — a patch nobody can hear-verify is hard to
accept. CI builds only the offline renderer (`JASS_Render`), so build and run
the Standalone yourself before opening a PR.

## Building

See [README → Build & run](README.md#build--run). Windows (MSVC) and Linux are
built by CI on every release; anything else is uncharted territory.
