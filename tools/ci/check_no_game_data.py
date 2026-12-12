#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fail when the tracked tree holds something that looks derived from the game.

This repository ships no game code, assets or keys. The check looks at file names, directory names, size and the first
bytes of every tracked file, so a renamed dump is caught as well. It is a safety net for pull requests, not a legal review.

    python tools/ci/check_no_game_data.py [--root .] [--allow tools/ci/game_data_allow.txt]

Exit code 0: clean. 1: something suspicious (listed). 2: usage error.
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

BAD_SUFFIXES = {
    ".nup", ".nsp", ".xci", ".nca", ".nso", ".nro", ".npdm", ".ard", ".arh", ".bdat", ".wilay",
    ".spv", ".spvasm", ".sav", ".tmb",
}
# directory names that only a local install or an extraction creates
BAD_DIRS = {"exefs", "romfs", "nup_dump", "shader_cache", "spirv", "shader-blocks", "pkg0"}
BAD_PREFIXES = ("xc1de/game/",)
# first bytes of Switch containers and of a SPIR-V module (little endian 0x07230203)
BAD_MAGIC = {
    b"NSO0": "NSO executable",
    b"NRO0": "NRO executable",
    b"NPDM": "NPDM metadata",
    b"HFS0": "partition filesystem",
    b"PFS0": "partition filesystem",
    b"NCA2": "NCA container",
    b"NCA3": "NCA container",
    b"\x03\x02\x23\x07": "SPIR-V module",
    b"MPRPRG01": "paired program list (generated from the game)",
}
MAX_BYTES = 8 * 1024 * 1024


def tracked_files(root: Path) -> list[Path]:
    if (root / ".git").exists():
        out = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], capture_output=True, check=True).stdout
        return [root / p for p in out.decode("utf-8", "surrogateescape").split("\0") if p]
    files = []
    for base, dirs, names in os.walk(root):
        dirs[:] = [d for d in dirs if d != ".git"]
        files.extend(Path(base) / n for n in names)
    return files


def load_allow(path: Path) -> set[str]:
    if not path.is_file():
        return set()
    return {ln.strip() for ln in path.read_text(encoding="utf-8").splitlines() if ln.strip() and not ln.startswith("#")}


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", default=".")
    ap.add_argument("--allow", default="tools/ci/game_data_allow.txt", help="file with repo-relative paths to skip, one per line")
    a = ap.parse_args(argv)
    root = Path(a.root).resolve()
    if not root.is_dir():
        print("check_no_game_data: no such folder: %s" % root, file=sys.stderr)
        return 2
    allow_path = Path(a.allow)
    allow = load_allow(allow_path if allow_path.is_absolute() else root / allow_path)

    problems: list[str] = []
    files = tracked_files(root)
    for f in files:
        rel = f.relative_to(root).as_posix()
        if rel in allow or not f.is_file():
            continue
        parts = rel.lower().split("/")
        if f.suffix.lower() in BAD_SUFFIXES:
            problems.append("%s: file type %s is not allowed here" % (rel, f.suffix.lower()))
            continue
        if any(p in BAD_DIRS for p in parts[:-1]) or any(rel.lower().startswith(p) for p in BAD_PREFIXES):
            problems.append("%s: lives in a folder that only an install or an extraction creates" % rel)
            continue
        size = f.stat().st_size
        if size > MAX_BYTES:
            problems.append("%s: %.1f MB is larger than %d MB (add it to the allow list if it is not game data)" % (rel, size / 1048576, MAX_BYTES // 1048576))
            continue
        try:
            with open(f, "rb") as fh:
                head = fh.read(8)
        except OSError:
            continue
        for magic, what in BAD_MAGIC.items():
            if head.startswith(magic):
                problems.append("%s: starts like a %s" % (rel, what))
                break

    if problems:
        print("check_no_game_data: %d suspicious file(s) among %d:" % (len(problems), len(files)))
        for p in problems:
            print("  - " + p)
        print("\nThis repository must not contain game data, keys, dumps or anything extracted from them.")
        return 1
    print("check_no_game_data: clean (%d files checked)" % len(files))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
