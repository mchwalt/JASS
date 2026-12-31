#!/usr/bin/env python3
"""Build the redistributable JASS orchestra zip from VSCO 2 Community Edition
(release asset, NOT repo content).

    python tools/build_orchestra_zip.py [--src-vsco DIR] [--out DIR]

Without --src-vsco the upstream repo is shallow-cloned into a temp folder (needs git
+ network, about 3 GB). The zip unzips straight into %AppData%\\JASS\\Samples\\ :

    JASS-VSCO-Orchestra.zip -> String/VSCO Strings, String/VSCO Violas,
                               Brass/VSCO Brass,   Brass/VSCO Horn
                               (each: <name>.sfz + Samples/*.wav + NOTICE.txt)

The sets are made by tools/orchestra-packs/vsco_sets.py (key ranges, velocity layers
and a volume= per zone; the recordings are copied as they are).

Licensing: VSCO 2 CE is CC0 1.0 - nothing is owed; NOTICE.txt names the source anyway.

The Sonatina Symphonic Orchestra sets (SSO Horns, SSO Chorus, ...) are NOT zipped
here: its licence (Creative Commons Sampling Plus 1.0) is not one to repackage a
selection under. Download the library and run tools/orchestra-packs/sso_sets.py.
"""
import argparse, subprocess, sys, tempfile, zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
UPSTREAM = "https://github.com/sgossner/VSCO-2-CE"
GROUPS = {"VSCO Strings": "String", "VSCO Violas": "String", "VSCO Brass": "Brass", "VSCO Horn": "Brass"}

NOTICE = """{name} - JASS edition
====================================

Samples: Versilian Studios Chamber Orchestra 2 Community Edition (VSCO 2 CE),
recorded by Sam Gossner and Simon Dalzell, sample cutting by Elan Hickler /
Soundemote. Released under CC0 1.0 Universal (public domain dedication).

Source:  https://github.com/sgossner/VSCO-2-CE
Licence: https://creativecommons.org/publicdomain/zero/1.0/

Made for JASS (https://github.com/mchwalt/JASS) by tools/orchestra-packs/vsco_sets.py:
  - the recordings are copied unchanged, the first round robin only
  - a new .sfz: key ranges halfway between the recorded notes, the velocity
    layers as zones, a volume= per zone (loud layer at -6 dBFS, each softer
    layer 3 dB under it), a release time
  - the recordings carry no loop points: a note ends with its recording

Install: unzip into %AppData%\\JASS\\Samples\\ - the sets appear in SAMPLER's
SET list under their group (String, Brass).
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src-vsco", type=Path, help="a checkout of sgossner/VSCO-2-CE (branch master)")
    ap.add_argument("--out", type=Path, default=REPO / "build" / "orchestra-pack")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        src = args.src_vsco
        if src is None:
            src = Path(tmp) / "VSCO-2-CE"
            subprocess.run(["git", "clone", "--depth", "1", UPSTREAM, str(src)], check=True)
        if not (src / "Strings").is_dir() or not (src / "Brass").is_dir():
            sys.exit(f"{src} is not a VSCO-2-CE checkout (no Strings/ and Brass/)")
        sets = Path(tmp) / "sets"
        sets.mkdir()
        subprocess.run([sys.executable, str(REPO / "tools" / "orchestra-packs" / "vsco_sets.py"), str(src), str(sets)], check=True)

        args.out.mkdir(parents=True, exist_ok=True)
        target = args.out / "JASS-VSCO-Orchestra.zip"
        with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for name, group in GROUPS.items():
                folder = sets / name
                if not folder.is_dir():
                    sys.exit(f"vsco_sets.py did not build '{name}'")
                (folder / "NOTICE.txt").write_text(NOTICE.format(name=name), encoding="utf-8", newline="\n")
                for f in sorted(folder.rglob("*")):
                    if f.is_file():
                        z.write(f, f"{group}/{name}/{f.relative_to(folder).as_posix()}")
        print(f"{target}  {target.stat().st_size / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
