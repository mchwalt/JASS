#!/usr/bin/env python3
"""PR guard (Story 9.5): check a pull request against docs/PRINCIPLES.md - mechanically.

No AI, no network, Python stdlib only. Reads nothing but git objects: nothing from the PR is
built or executed. One interface for the GitHub workflow (.github/workflows/pr-guard.yml),
a local dry run and the /pr-check skill:

    python -I .github/pr-guard/guard.py --base <rev> --head <rev>
        [--title TEXT | --title-file FILE] [--body-file FILE] [--summary OUT.md]
    python -I .github/pr-guard/guard.py --self-check

Two levels: a VIOLATION turns the check red (exit 1), a NOTE is shown only (exit 0).
The rules are listed in fundamental-paths.txt (path rules) and below (mechanical checks).
Everything that comes from the PR (paths, title, body, commit messages) is untrusted: it is
never echoed raw - the summary escapes it, stdout never shows title, body or messages.
"""

import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RULES_FILE = os.path.join(HERE, "fundamental-paths.txt")

VIOLATION = "violation"
NOTE = "note"

# New binary files here need a licence check by hand (P-PROC-5) - a note, not red.
BINARY_NOTE_GLOBS = ["Samples/**", "Wavetables/**", "DemoPresets/**"]

TITLE_RE = re.compile(
    r"^(feat|fix|docs|chore|refactor|perf|test|build|ci|style|revert)(\([^)]+\))?!?: .+")
# Merge commits git writes itself (a fork that merged develop in) are not judged by P-PROC-1.
GIT_MERGE_RE = re.compile(r"^Merge (branch|pull request|remote-tracking branch|tag|commit) ")
ATTRIBUTION_RES = [
    re.compile(r"^\s*Co-Authored-By:.*(claude|copilot|gpt|anthropic|openai|gemini|cursor|\[bot\])",
               re.IGNORECASE | re.MULTILINE),
    re.compile(r"Generated with \[?(Claude|Copilot|ChatGPT|Cursor|Gemini)", re.IGNORECASE),
]
POPUP_RE = re.compile(r"\bjuce::PopupMenu\b|showMenuAsync|isPopupMenu\s*\(|isRightButtonDown\s*\(")
# P-MOD-4: a module descriptor is assembled in the module's own files and nowhere else ...
MODULE_ASSEMBLY_RE = re.compile(
    r'#\s*include\s*"[^"]*\b(AllModules|\w+Specs|\w+Bind)\.h"|\bmakeModuleDescriptor\b')
# ... and nobody outside reaches a module by an id it spells itself: an id is data (a help id, a
# controller entry, an id the module registered in its port), never a literal.
MODULE_REACH_RE = re.compile(r'\bmoduleById\s*\(\s*"')
TRAILING_COMMENT_RE = re.compile(r'\s//.*$')   # a name in a trailing comment is no code (an include path has no " //")
MODULE_HOMES = ("Source/Modules/", "Source/UI/rack/", "Source/Tools/")
# Story 9.6: every file dialog and message box goes through the one door (Source/UI/Dialogs.h), so
# a selftest can answer it and no system window opens in a test run.
DIALOG_RE = re.compile(r"\bjuce::(FileChooser|NativeMessageBox|AlertWindow)\b")
DIALOG_DOOR = "Source/UI/Dialogs.h"
FORMAT_BUMP_RE = re.compile(r"kFormatVersion\s*=")
FORMAT_GATE_RE = re.compile(r"\b(fileVersion|ver)\s*<")
# P-PROC-2 escape hatch: a line that is exactly the statement - not the phrase anywhere (the PR
# template mentions it in its checklist), and never inside an HTML comment.
NOT_USER_VISIBLE_RE = re.compile(r"^\s*not user-visible\.?\s*$", re.IGNORECASE | re.MULTILINE)
HTML_COMMENT_RE = re.compile(r"<!--.*?-->", re.DOTALL)
# Changes here ship into the app and need a CHANGELOG entry (P-PROC-2).
USER_VISIBLE_PREFIXES = ("Source/", "Resources/", "DemoPresets/", "Samples/", "Wavetables/")
PRESET_IO = "Source/Audio/PresetIO.h"
HELP_RE = re.compile(r"^Resources/(EN|DE)/([^/]+\.md)$")

# Working directory for every git call (None = the current one); the self-check fixture sets it.
CWD = None


def says_not_user_visible(body):
    return bool(body) and NOT_USER_VISIBLE_RE.search(HTML_COMMENT_RE.sub("", body)) is not None


# --------------------------------------------------------------------------------------------
# Glob semantics (documented in the head of fundamental-paths.txt):
#   *    any run of characters inside one path segment (never crosses '/')
#   ?    one character inside one path segment
#   **   any run of characters across segments; 'a/**/b' also matches 'a/b'
#   anything else is literal; a pattern matches the whole path, case-sensitive.
# --------------------------------------------------------------------------------------------
def glob_to_regex(glob):
    out = []
    i = 0
    n = len(glob)
    while i < n:
        c = glob[i]
        if c == "*":
            if i + 1 < n and glob[i + 1] == "*":
                if i + 2 < n and glob[i + 2] == "/":
                    out.append("(?:.*/)?")      # '**/' : zero or more whole segments
                    i += 3
                else:
                    out.append(".*")            # '**'  : anything, across segments
                    i += 2
                continue
            out.append("[^/]*")
        elif c == "?":
            out.append("[^/]")
        else:
            out.append(re.escape(c))
        i += 1
    return re.compile("^" + "".join(out) + "$")


def glob_match(glob, path):
    return glob_to_regex(glob).match(path) is not None


def load_rules(path=RULES_FILE):
    rules = []
    with open(path, encoding="utf-8") as f:
        for lineno, raw in enumerate(f, 1):
            line = raw.rstrip("\r\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 2 or not parts[0] or not parts[1].strip():
                raise SystemExit(f"{path}:{lineno}: expected 'glob<TAB>P-id'")
            rules.append((parts[0], glob_to_regex(parts[0]), parts[1].strip()))
    return rules


# --------------------------------------------------------------------------------------------
# git
# --------------------------------------------------------------------------------------------
def git(*args):
    cmd = ["git", "-c", "core.quotepath=false", *args]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, cwd=CWD)
    if r.returncode != 0:
        sys.stderr.write("guard: git failed: " + " ".join(args[:3]) + "\n"
                         + r.stderr.decode("utf-8", "replace"))
        raise SystemExit(2)
    return r.stdout.decode("utf-8", "replace")


def git_ok(*args):
    return subprocess.run(["git", *args], stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL, cwd=CWD).returncode == 0


def changed_files(base, head):
    """[(status letter, path)] - --no-renames, so a rename is D + A."""
    raw = git("diff", "--no-renames", "--no-ext-diff", "--name-status", "-z",
              f"{base}...{head}")
    toks = raw.split("\0")
    out = []
    i = 0
    while i + 1 < len(toks):
        status = toks[i]
        if not status:
            i += 1
            continue
        out.append((status[0], toks[i + 1]))
        i += 2
    return out


def binary_paths(base, head):
    raw = git("diff", "--no-renames", "--no-ext-diff", "--numstat", "-z", f"{base}...{head}")
    out = set()
    for tok in raw.split("\0"):
        parts = tok.split("\t", 2)
        if len(parts) == 3 and parts[0] == "-" and parts[1] == "-":
            out.add(parts[2])
    return out


def _unquote(p):
    """git C-quotes paths with unusual characters: "a\\tb" -> a<TAB>b (octal escapes too)."""
    if not (len(p) >= 2 and p[0] == '"' and p[-1] == '"'):
        return p
    body = p[1:-1].encode("utf-8")
    out = bytearray()
    i = 0
    simple = {ord("n"): 10, ord("t"): 9, ord("r"): 13, ord('"'): 34, ord("\\"): 92,
              ord("a"): 7, ord("b"): 8, ord("f"): 12, ord("v"): 11}
    while i < len(body):
        c = body[i]
        if c == 92 and i + 1 < len(body):
            d = body[i + 1]
            if 48 <= d <= 55:
                out.append(int(body[i + 1:i + 4], 8))
                i += 4
                continue
            out.append(simple.get(d, d))
            i += 2
            continue
        out.append(c)
        i += 1
    return out.decode("utf-8", "replace")


def added_lines(base, head):
    """{path: [(new line number, text)]} for every added line (-U0)."""
    raw = git("diff", "--no-renames", "--no-ext-diff", "--no-color", "-U0",
              "--src-prefix=a/", "--dst-prefix=b/", f"{base}...{head}")
    result = {}
    path = None
    remaining_new = remaining_old = 0
    lineno = 0
    hunk_re = re.compile(r"^@@ -\d+(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")
    for line in raw.split("\n"):
        if remaining_new > 0 or remaining_old > 0:
            if line.startswith("+"):
                result.setdefault(path, []).append((lineno, line[1:]))
                lineno += 1
                remaining_new -= 1
                continue
            if line.startswith("-"):
                remaining_old -= 1
                continue
            if line.startswith("\\"):           # "\ No newline at end of file"
                continue
            remaining_new = remaining_old = 0    # malformed - fall through to headers
        if line.startswith("diff --git "):
            path = None
        elif line.startswith("+++ "):
            target = line[4:]
            path = None if target == "/dev/null" else _unquote(target)
            if path is not None and path.startswith("b/"):
                path = path[2:]
        elif line.startswith("@@ "):
            m = hunk_re.match(line)
            if m:
                remaining_old = int(m.group(1)) if m.group(1) is not None else 1
                lineno = int(m.group(2))
                remaining_new = int(m.group(3)) if m.group(3) is not None else 1
    return result


def commit_messages(base, head):
    """[(short sha, message)] for the PR's own commits."""
    raw = git("log", "--format=%h%x01%B%x00", f"{base}..{head}")
    out = []
    for rec in raw.split("\0"):
        rec = rec.strip("\n")
        if "\x01" in rec:
            sha, msg = rec.split("\x01", 1)
            out.append((sha.strip(), msg))
    return out


def unreleased_range(text):
    """(first, last) 1-based line numbers of the ## [Unreleased] section body, or None."""
    lines = text.split("\n")
    start = None
    for i, line in enumerate(lines, 1):
        if start is None:
            if line.strip().lower().startswith("## [unreleased]"):
                start = i
        elif line.startswith("## "):
            return (start + 1, i - 1)
    return (start + 1, len(lines)) if start is not None else None


# --------------------------------------------------------------------------------------------
# checks
# --------------------------------------------------------------------------------------------
def is_comment(text):
    s = text.strip()
    return s.startswith("//") or s.startswith("/*") or s.startswith("*")


def run_checks(base, head, title, body):
    findings = []                                   # (level, rule, file, finding)

    def add(level, rule, path, text):
        findings.append((level, rule, path, text))

    files = changed_files(base, head)
    paths = [p for _, p in files]
    status = {p: s for s, p in files}
    added = added_lines(base, head)
    binaries = binary_paths(base, head)
    messages = commit_messages(base, head)

    # Path rules (fundamental-paths.txt).
    rules = load_rules()
    for p in paths:
        ids = []
        for glob, rx, pid in rules:
            if rx.match(p) and pid not in ids:
                ids.append(pid)
        if ids:
            add(VIOLATION, ", ".join(ids), p,
                f"touches {p} - fundamental ({', '.join(ids)}): discuss in an issue first")

    # New binary files under the asset folders: licence check by hand.
    for p in paths:
        if status[p] == "A" and p in binaries and any(glob_match(g, p) for g in BINARY_NOTE_GLOBS):
            add(NOTE, "P-PROC-5", p, "new binary asset - check its licence by hand")

    # P-PROC-1: Conventional Commits.
    if title is None:
        add(NOTE, "P-PROC-1", "", "no title given - PR title not checked")
    elif not TITLE_RE.match(title.strip()):
        add(VIOLATION, "P-PROC-1", "",
            "PR title is not a Conventional Commits title (type(scope): text)")
    for sha, msg in messages:
        first = msg.strip().split("\n", 1)[0] if msg.strip() else ""
        if GIT_MERGE_RE.match(first):
            continue
        if not TITLE_RE.match(first):
            add(NOTE, "P-PROC-1", "", f"commit {sha}: message is not Conventional Commits")

    # P-PROC-2: CHANGELOG entry under ## [Unreleased].
    user_visible = [p for p in paths if p.startswith(USER_VISIBLE_PREFIXES)]
    if user_visible:
        has_entry = False
        if "CHANGELOG.md" in added and git_ok("cat-file", "-e", f"{head}:CHANGELOG.md"):
            rng = unreleased_range(git("show", f"{head}:CHANGELOG.md"))
            if rng:
                has_entry = any(rng[0] <= n <= rng[1] and t.strip()
                                for n, t in added["CHANGELOG.md"])
        if not has_entry:
            if says_not_user_visible(body):
                add(NOTE, "P-PROC-2", "CHANGELOG.md",
                    "shipped files changed, no CHANGELOG entry - PR says not user-visible")
            else:
                add(VIOLATION, "P-PROC-2", "CHANGELOG.md",
                    "shipped files (Source/, Resources/, DemoPresets/, Samples/, Wavetables/) "
                    "changed but no entry under ## [Unreleased] (or a line 'not user-visible' "
                    "on its own in the PR description)")

    # P-PROC-3: no AI attribution.
    if body and any(rx.search(body) for rx in ATTRIBUTION_RES):
        add(VIOLATION, "P-PROC-3", "", "PR description carries an AI attribution line")
    for sha, msg in messages:
        if any(rx.search(msg) for rx in ATTRIBUTION_RES):
            add(VIOLATION, "P-PROC-3", "", f"commit {sha}: AI attribution line")

    # P-UI-1: no context menus / right-click as a feature surface (added lines only).
    for p, lines in sorted(added.items()):
        if not p.startswith("Source/"):
            continue
        for n, t in lines:
            if not is_comment(t) and POPUP_RE.search(t):
                add(VIOLATION, "P-UI-1", f"{p}:{n}",
                    "adds a popup / right-click menu - use a visible control")

    # The one door (9.6): no file dialog or message box made outside Dialogs.h (added lines only).
    for p, lines in sorted(added.items()):
        if not p.startswith("Source/") or p == DIALOG_DOOR:
            continue
        for n, t in lines:
            if not is_comment(t) and DIALOG_RE.search(TRAILING_COMMENT_RE.sub("", t)):
                add(VIOLATION, "one door", f"{p}:{n}",
                    "opens a file dialog or a message box directly - ask for it through "
                    "Source/UI/Dialogs.h (a selftest answers it there)")

    # P-MOD-4: no module descriptor assembled outside the module files (added lines only).
    for p, lines in sorted(added.items()):
        if not p.startswith("Source/") or p.startswith(MODULE_HOMES):
            continue
        for n, t in lines:
            if is_comment(t):
                continue
            code = TRAILING_COMMENT_RE.sub("", t)
            if MODULE_ASSEMBLY_RE.search(code):
                add(VIOLATION, "P-MOD-4", f"{p}:{n}",
                    "includes a module spec / bind header or builds a module descriptor outside "
                    "Source/Modules - a module is complete in its own files")
            elif MODULE_REACH_RE.search(code):
                add(VIOLATION, "P-MOD-4", f"{p}:{n}",
                    "reaches a module by a literal id - what the instrument needs from a module "
                    "goes through the module's port")

    # P-STATE-4: format-version bump needs a version-gated migration.
    pio = added.get(PRESET_IO, [])
    bumps = [n for n, t in pio if not is_comment(t) and FORMAT_BUMP_RE.search(t)]
    if bumps and not any(not is_comment(t) and FORMAT_GATE_RE.search(t) for _, t in pio):
        add(VIOLATION, "P-STATE-4", f"{PRESET_IO}:{bumps[0]}",
            "kFormatVersion changes without an added version-gated migration line")

    # P-TEXT-1 / P-MOD-3: help ships in EN and DE with the same files.
    for p in paths:
        m = HELP_RE.match(p)
        if not m:
            continue
        lang, name = m.groups()
        twin_lang = "DE" if lang == "EN" else "EN"
        twin = f"Resources/{twin_lang}/{name}"
        s = status[p]
        twin_in_head = git_ok("cat-file", "-e", f"{head}:{twin}")
        if s == "A" and not twin_in_head:
            add(VIOLATION, "P-TEXT-1, P-MOD-3", p, f"help file added without its twin {twin}")
        elif s == "D" and twin_in_head:
            add(VIOLATION, "P-TEXT-1, P-MOD-3", p, f"help file deleted, its twin {twin} stays")
        elif s == "M" and twin not in status:
            add(NOTE, "P-TEXT-1", p, f"only one language changed - check {twin}")

    return findings


# --------------------------------------------------------------------------------------------
# output
# --------------------------------------------------------------------------------------------
def md_escape(s, limit=200):
    """Table-cell safe: no HTML, no code spans, no links / images / emphasis, one line."""
    s = s.replace("&", "&amp;").replace("\\", "&#92;")
    s = s.replace("<", "&lt;").replace(">", "&gt;").replace("|", "&#124;").replace("`", "&#96;")
    for ch, ent in (("[", "&#91;"), ("]", "&#93;"), ("(", "&#40;"), (")", "&#41;"),
                    ("!", "&#33;"), ("*", "&#42;"), ("_", "&#95;")):
        s = s.replace(ch, ent)
    s = re.sub(r"[\r\n\t\x00-\x1f\x7f]", " ", s)
    return s if len(s) <= limit else s[:limit] + "..."


def plain_escape(s, limit=200):
    """For stdout: no control characters, so nothing can start a ::workflow-command:: line."""
    s = re.sub(r"[\x00-\x1f\x7f]", "?", s)
    return s if len(s) <= limit else s[:limit] + "..."


def summary_markdown(findings, nfiles):
    v = sum(1 for f in findings if f[0] == VIOLATION)
    n = len(findings) - v
    out = ["## PR guard - principles check (docs/PRINCIPLES.md)", ""]
    if v:
        out.append(f"**{v} violation(s), {n} note(s)** in {nfiles} changed file(s). "
                   "A violation is not a verdict: it says what needs an issue or a fix first.")
    else:
        out.append(f"**No violation**, {n} note(s), {nfiles} changed file(s).")
    if findings:
        out += ["", "| Level | Rule | File | Finding |", "|---|---|---|---|"]
        order = sorted(findings, key=lambda f: (f[0] != VIOLATION, f[1], f[2]))
        for level, rule, path, text in order:
            out.append(f"| {level} | {md_escape(rule)} | {md_escape(path)} | {md_escape(text)} |")
    out += ["", "_Mechanical check, no AI. The maintainer decides; nothing is closed "
            "automatically._", ""]
    return "\n".join(out)


# --------------------------------------------------------------------------------------------
# self-check
# --------------------------------------------------------------------------------------------
GLOB_CASES = [
    # (glob, path, expected)
    ("CMakeLists.txt", "CMakeLists.txt", True),
    ("CMakeLists.txt", "tools/CMakeLists.txt", False),
    ("JUCE", "JUCE", True),
    ("JUCE", "JUCE/modules/x.h", False),
    ("Source/Modules/ModuleRegistry.*", "Source/Modules/ModuleRegistry.cpp", True),
    ("Source/Modules/ModuleRegistry.*", "Source/Modules/ModuleRegistry.h", True),
    ("Source/Modules/ModuleRegistry.*", "Source/Modules/ModuleRegistryX.h", False),
    ("Source/Modules/ModuleRegistry.*", "Source/Modules/ModuleRegistry.d/x.h", False),
    ("Source/Modules/*Specs.h", "Source/Modules/OscSpecs.h", True),
    ("Source/Modules/*Specs.h", "Source/Modules/sub/OscSpecs.h", False),
    ("Source/UI/rack/**", "Source/UI/rack/Rack.cpp", True),
    ("Source/UI/rack/**", "Source/UI/rack/sub/deep/X.h", True),
    ("Source/UI/rack/**", "Source/UI/racks/Rack.cpp", False),
    ("Source/UI/rack/**", "Source/UI/Rack.cpp", False),
    (".github/**", ".github/workflows/ci.yml", True),
    (".github/**", "x/.github/a", False),
    ("Source/**/Specs.h", "Source/Specs.h", True),
    ("Source/**/Specs.h", "Source/a/b/Specs.h", True),
    ("Source/**/Specs.h", "Source/a/bSpecs.h", False),
    ("Resources/?E/*.md", "Resources/DE/lfo.md", True),
    ("Resources/?E/*.md", "Resources/EN/sub/lfo.md", False),
    ("docs/PRINCIPLES.md", "docs/PRINCIPLESXmd", False),     # '.' is literal
]


def self_check():
    fails = 0
    for glob, path, want in GLOB_CASES:
        got = glob_match(glob, path)
        ok = got == want
        fails += not ok
        print(f"{'ok  ' if ok else 'FAIL'} glob {glob!r:40} {path!r:40} -> {got}")
    # Regex spot checks.
    regex_cases = [
        (TITLE_RE, "feat(ui): x", True), (TITLE_RE, "fix!: x", True),
        (TITLE_RE, "Feature: x", False), (TITLE_RE, "feat(ui) x", False),
        (POPUP_RE, "juce::PopupMenu m;", True), (POPUP_RE, "if (e.mods.isPopupMenu())", True),
        (POPUP_RE, "MyPopupMenuish x;", False),
        (DIALOG_RE, "juce::NativeMessageBox::showMessageBoxAsync (icon, title, text);", True),
        (DIALOG_RE, "chooser = std::make_unique<juce::FileChooser> (title, start, wildcard);", True),
        (DIALOG_RE, "juce::AlertWindow::showMessageBoxAsync (icon, title, text);", True),
        (DIALOG_RE, "Dialogs::FilePicker presetChooser;", False),
        (FORMAT_BUMP_RE, "constexpr int kFormatVersion = 13;", True),
        (FORMAT_GATE_RE, "if (r.fileVersion < 13) migrate(a);", True),
        (FORMAT_GATE_RE, "if (ver < 13) migrate(a);", True),
        (FORMAT_GATE_RE, "if (driver < x) go();", False),
        (ATTRIBUTION_RES[0], "Co-authored-by: Gemini <x@example.org>", True),
        (ATTRIBUTION_RES[0], "Co-Authored-By: Claude <noreply@anthropic.com>", True),
        (ATTRIBUTION_RES[0], "Co-Authored-By: Jane Doe <jane@example.org>", False),
        (ATTRIBUTION_RES[1], "Generated with [Claude Code](https://x)", True),
        (ATTRIBUTION_RES[1], "Generated with CMake", False),
    ]
    for rx, text, want in regex_cases:
        got = rx.search(text) is not None
        ok = got == want
        fails += not ok
        print(f"{'ok  ' if ok else 'FAIL'} regex {text!r:50} -> {got}")
    # The rules file must parse.
    try:
        n = len(load_rules())
        print(f"ok   rules file parses ({n} rules)")
    except SystemExit as e:
        fails += 1
        print(f"FAIL rules file: {e}")
    esc = md_escape("a|b`c<d>\ne[x](http://e)![i](j)*_\\&")
    ok = not any(ch in esc for ch in "|`<>\n[]()!*_\\") and "&amp;" in esc
    fails += not ok
    print(f"{'ok  ' if ok else 'FAIL'} summary escaping -> {esc}")
    for quoted, want in (('"Resources/EN/caf\\303\\251\\tx.md"', "Resources/EN/caf\u00e9\tx.md"),
                         ('"Resources/DE/\u00dcbung\\tx.md"', "Resources/DE/\u00dcbung\tx.md"),
                         ("plain/path.md", "plain/path.md")):
        got = _unquote(quoted)
        ok = got == want
        fails += not ok
        print(f"{'ok  ' if ok else 'FAIL'} unquote {quoted!r} -> {got!r}")
    fails += fixture_check()
    print(f"self-check: {'PASS' if not fails else f'{fails} FAIL'}")
    return 0 if not fails else 1


def fixture_check():
    """Run run_checks on a throwaway git repo and compare the exact (level, rule, file) results."""
    global CWD
    import shutil
    import tempfile
    tmp = tempfile.mkdtemp(prefix="pr-guard-selfcheck-")
    saved = CWD
    CWD = tmp
    fails = 0

    def g(*args):
        r = subprocess.run(["git", "-c", "user.name=guard", "-c", "user.email=guard@example.invalid",
                            *args], cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode != 0:
            raise RuntimeError("git " + " ".join(args) + ": " + r.stderr.decode("utf-8", "replace"))

    def write(rel, text, mode="w"):
        full = os.path.join(tmp, *rel.split("/"))
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, mode, encoding="utf-8", newline="\n") as f:
            f.write(text)

    def read(rel):
        with open(os.path.join(tmp, *rel.split("/")), encoding="utf-8", newline="") as f:
            return f.read()

    def commit(msg):
        g("add", "-A")
        g("commit", "-q", "--allow-empty", "-m", msg)

    def branch(name, frm="base"):
        g("checkout", "-q", "-B", name, frm)

    def changelog_unreleased():
        write("CHANGELOG.md", read("CHANGELOG.md").replace("### Added\n", "### Added\n- new.\n", 1))

    def changelog_old_section():
        write("CHANGELOG.md", read("CHANGELOG.md").replace("- older.\n", "- older.\n- late.\n", 1))

    def expect(label, head, want, title="feat(x): y", body=None):
        nonlocal fails
        got = sorted((lv, rule, f) for lv, rule, f, _ in run_checks("base", head, title, body))
        ok = got == sorted(want)
        fails += not ok
        print(f"{'ok  ' if ok else 'FAIL'} fixture {label}" + ("" if ok else f": got {got}"))

    try:
        g("init", "-q")
        g("config", "core.autocrlf", "false")
        write("CHANGELOG.md", "# Changelog\n\n## [Unreleased]\n\n### Added\n- old.\n\n"
                              "## [1.0] - 2026-01-01\n\n- older.\n")
        write("Source/Engine.cpp", "int a = 1;\n")
        write("Resources/EN/lfo.md", "# LFO\n")
        write("Resources/DE/lfo.md", "# LFO\n")
        write("Source/Audio/PresetIO.h", "constexpr int kFormatVersion = 12;\n"
                                         "void load(int fileVersion) {\n}\n")
        write("README.md", "readme\n")
        commit("chore: base")
        g("tag", "base")

        branch("ok")
        write("Source/Engine.cpp", "int b = 2;\n", "a")
        changelog_unreleased()
        commit("feat(engine): b")
        expect("Source change + Unreleased line -> clean", "ok", [])

        branch("old")
        write("Source/Engine.cpp", "int b = 2;\n", "a")
        changelog_old_section()
        commit("feat(engine): b")
        expect("CHANGELOG line in an older section -> P-PROC-2", "old",
               [(VIOLATION, "P-PROC-2", "CHANGELOG.md")])

        branch("nocl")
        write("Source/Engine.cpp", "int b = 2;\n", "a")
        commit("refactor(engine): b")
        tpl = os.path.join(HERE, "..", "pull_request_template.md")
        if os.path.exists(tpl):
            with open(tpl, encoding="utf-8") as f:
                tpl_body = f.read()
        else:
            tpl_body = "<!-- not user-visible -->\n- [ ] or a line `not user-visible` on its own\n"
        expect("body = PR template text -> still P-PROC-2 violation", "nocl",
               [(VIOLATION, "P-PROC-2", "CHANGELOG.md")], body=tpl_body)
        expect("body with a 'not user-visible' line -> note", "nocl",
               [(NOTE, "P-PROC-2", "CHANGELOG.md")], body=tpl_body + "\nNot user-visible.\n")

        branch("popup")
        write("Source/Engine.cpp", "void f() { juce::PopupMenu m; }\n// juce::PopupMenu x;\n", "a")
        changelog_unreleased()
        commit("feat(ui): popup")
        expect("juce::PopupMenu -> P-UI-1 at line 2", "popup",
               [(VIOLATION, "P-UI-1", "Source/Engine.cpp:2")])

        branch("dialog")
        write("Source/Engine.cpp", 'juce::NativeMessageBox::showMessageBoxAsync (icon, "t", "x");\n'
                                   '// juce::AlertWindow in a comment\nint y = 0;   // not juce::FileChooser\n'
                                   'auto c = std::make_unique<juce::FileChooser> ("t");\n', "a")
        write("Source/UI/Dialogs.h", "chooser = std::make_unique<juce::FileChooser> (title, start, wildcard);\n")
        changelog_unreleased()
        commit("feat(ui): a box of its own")
        expect("a message box and a file chooser outside Dialogs.h -> one door, twice; Dialogs.h itself is the door",
               "dialog", [(VIOLATION, "one door", "Source/Engine.cpp:2"), (VIOLATION, "one door", "Source/Engine.cpp:5")])

        branch("assembly")
        write("Source/Engine.cpp", '#include "Modules/FilterSpecs.h"\nauto d = makeModuleDescriptor (m);\n'
                                   '#include "Modules/ModuleBuild.h"\n// makeModuleDescriptor\n'
                                   '#include "../Modules/AllModules.h"\n#include "Modules/PercBind.h"\n'
                                   'int x = 0;   // not makeModuleDescriptor, not moduleById ("perc")\n'
                                   'rack->moduleById ("perc")->refresh();\nrack->moduleById (port.moduleId);\n', "a")
        write("Source/Modules/NewBind.h", '#include "NewSpecs.h"\n')
        write("Source/Tools/Check.cpp", "auto d = makeModuleDescriptor (m);\n")
        write("Source/UI/rack/Check.h", 'auto* f = moduleById ("master");\n')
        changelog_unreleased()
        commit("feat(ui): assemble a module in the engine")
        # Lines 4, 5, 8 and 10 of Engine.cpp stay clean: the build header, a comment line, a trailing
        # comment, an id that is data. The module homes are exempt; NewBind.h is the fundamental-paths
        # rule's entry (a new file in Source/Modules), not this check's - as is rack/Check.h's.
        expect("spec / bind / AllModules include, makeModuleDescriptor, a literal moduleById outside the module homes -> P-MOD-4, five times",
               "assembly",
               [(VIOLATION, "P-MOD-4", "Source/Engine.cpp:2"), (VIOLATION, "P-MOD-4", "Source/Engine.cpp:3"),
                (VIOLATION, "P-MOD-4", "Source/Engine.cpp:6"), (VIOLATION, "P-MOD-4", "Source/Engine.cpp:7"),
                (VIOLATION, "P-MOD-4", "Source/Engine.cpp:9"), (VIOLATION, "P-MOD-4", "Source/Modules/NewBind.h"),
                (VIOLATION, "P-RACK-1..3", "Source/UI/rack/Check.h")])

        branch("help")
        write("Resources/EN/new.md", "# New\n")
        changelog_unreleased()
        commit("docs(help): new")
        expect("EN help added without DE -> violation", "help",
               [(VIOLATION, "P-TEXT-1, P-MOD-3", "Resources/EN/new.md")])

        branch("bump")
        write("Source/Audio/PresetIO.h",
              read("Source/Audio/PresetIO.h").replace("= 12;", "= 13;"))
        changelog_unreleased()
        commit("feat(preset): v13")
        expect("kFormatVersion bump without gate -> P-STATE-4", "bump",
               [(VIOLATION, "P-STATE-1/4", "Source/Audio/PresetIO.h"),
                (VIOLATION, "P-STATE-4", "Source/Audio/PresetIO.h:1")])

        branch("gated")
        write("Source/Audio/PresetIO.h",
              read("Source/Audio/PresetIO.h").replace("= 12;", "= 13;")
              .replace("{\n}", "{\n    if (fileVersion < 13) migrate();\n}"))
        changelog_unreleased()
        commit("feat(preset): v13")
        expect("kFormatVersion bump with fileVersion < 13 -> no P-STATE-4", "gated",
               [(VIOLATION, "P-STATE-1/4", "Source/Audio/PresetIO.h")])

        branch("side")
        write("README.md", "side\n", "a")
        commit("docs(readme): side")
        branch("merge")
        write("README.md", "top\n" + read("README.md"))
        commit("docs(readme): top")
        g("merge", "-q", "--no-ff", "--no-edit", "side")
        expect("git merge commit skipped by P-PROC-1", "merge", [])

        branch("badmsg")
        write("README.md", "x\n", "a")
        commit("fixed stuff")
        expect("non-conventional commit message -> P-PROC-1 note", "badmsg",
               [(NOTE, "P-PROC-1", "")])
    except Exception as e:                       # a broken fixture is a failed self-check
        fails += 1
        print(f"FAIL fixture setup: {e}")
    finally:
        CWD = saved
        shutil.rmtree(tmp, ignore_errors=True)
    return fails


def main():
    if hasattr(sys.stdout, "reconfigure"):       # piped stdout on Windows would be cp1252
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--base")
    ap.add_argument("--head")
    ap.add_argument("--title", help="PR title (the workflow and the skill use --title-file)")
    ap.add_argument("--title-file", help="read the PR title from this file")
    ap.add_argument("--body-file")
    ap.add_argument("--summary", help="append the markdown summary to this file")
    ap.add_argument("--self-check", action="store_true")
    a = ap.parse_args()
    if a.self_check:
        return self_check()
    if not a.base or not a.head:
        ap.error("--base and --head are required (or --self-check)")
    title = a.title
    if a.title_file:
        with open(a.title_file, encoding="utf-8", errors="replace") as f:
            title = f.read().strip()
    body = None
    if a.body_file:
        with open(a.body_file, encoding="utf-8", errors="replace") as f:
            body = f.read()

    findings = run_checks(a.base, a.head, title, body)
    nfiles = len(changed_files(a.base, a.head))
    md = summary_markdown(findings, nfiles)
    if a.summary:
        with open(a.summary, "a", encoding="utf-8", newline="\n") as f:
            f.write(md)
    v = sum(1 for f in findings if f[0] == VIOLATION)
    for level, rule, path, text in sorted(findings, key=lambda f: (f[0] != VIOLATION, f[1])):
        print(f"{level.upper():9} {plain_escape(rule):20} {plain_escape(path)} - {plain_escape(text)}")
    print(f"guard: {v} violation(s), {len(findings) - v} note(s), {nfiles} file(s)")
    return 1 if v else 0


if __name__ == "__main__":
    sys.exit(main())
