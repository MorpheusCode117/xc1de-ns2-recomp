#!/usr/bin/env python3
"""Pull every NVN2 shader block out of your own Xenoblade Chronicles: Definitive Edition (Switch 2 Edition) files.

    python tools/shader/cache/extract_xc1de.py --romfs <romfs> [--romfs <dlc romfs> ...] --out <blocks dir>

The game keeps its shaders in two places: the plain containers (monolib/shader/*.wishp and ndsr.pck) and groups
embedded in ordinary resource files (.wismt, .wilay, .wimdo, .wiefb, .wismda ...), often inside zlib streams
("xbc1" records). This walks the files of one or more romfs trees, inflates every xbc1 stream, and hands each
blob to extract_embedded.parse_record, which knows the group layout (control sections, code areas) and the NDSR
container. The result is a folder of code_<id>.bin / ctrl_<id>.bin pairs plus manifest.tsv, the layout
build_cache.py takes with --blocks.

A block's id is the first 16 hex digits of the SHA-1 of its code: the id the runtime asks the cache for. Pass
--known with a shader_cache\\spirv\\results.tsv (or a folder of code_*.bin from a run) to see how many of the
shaders a real session asked for this scan found.

Nothing derived from the game is stored in the repository: the output goes where you point --out.
"""
import argparse
import collections
from concurrent.futures import ThreadPoolExecutor
import mmap
import os
import struct
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_embedded as ee  # noqa: E402

XBC1 = b"xbc1"
# Files that cannot hold shader code (audio, video, textures, data tables). Everything else is scanned: a wrong
# skip would silently lose shaders, a wasted scan only costs seconds.
SKIP_EXT = {".webm", ".wem", ".bnk", ".mot", ".bdat", ".sb", ".mcapk", ".witex", ".witx", ".wiltp", ".txt", ".ini",
            ".wifnt", ".bin", ".data", ".wilgt", ".pcbeb", ".pcbeh", ".chr", ".wiidcm", ".winvda"}
# .pck is the sound banks (Default.pck, BGM.pck ...) except ndsr.pck, the upscaler's shader container.
PCK_OK = {"ndsr.pck"}
RAW_LIMIT = 256 << 20


def candidates(roots):
    for root in roots:
        for d, _dirs, files in os.walk(root):
            for name in files:
                low = name.lower()
                ext = os.path.splitext(low)[1]
                if ext == ".pck" and low not in PCK_OK:
                    continue
                if ext in SKIP_EXT:
                    continue
                yield os.path.join(d, name)


def blobs(path):
    """The byte strings of one file that can hold shader groups: the file itself and every inflated xbc1 stream."""
    size = os.path.getsize(path)
    if size == 0:
        return
    with open(path, "rb") as f:
        mm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        try:
            if size <= RAW_LIMIT:
                yield mm[:]
            pos = mm.find(XBC1)
            while pos >= 0:
                if pos + 0x30 <= size:
                    kind, unc, comp = struct.unpack_from("<III", mm, pos + 4)
                    # zlib records only (kind 1): zstd ones (kind 3) decode to blocks with the wrong stage (XC3 finding)
                    if kind == 1 and 0 < comp <= size - pos - 0x30 and 0 < unc <= (1 << 30):
                        try:
                            data = zlib.decompress(mm[pos + 0x30:pos + 0x30 + comp])
                        except zlib.error:
                            data = None
                        if data is not None and len(data) == unc:
                            yield data
                pos = mm.find(XBC1, pos + 4)
        finally:
            mm.close()


def load_known(path):
    known = set()
    if not path or not os.path.exists(path):
        return known
    if os.path.isdir(path):
        for n in os.listdir(path):
            if n.startswith("code_") and n.endswith(".bin"):
                known.add(n[5:-4])
            elif n.endswith(".spv"):
                known.add(n[:-4])
        return known
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f.read().splitlines()[1:]:
            h = line.split("\t", 1)[0]
            if len(h) == 16:
                known.add(h)
    return known


def main(argv):
    ap = argparse.ArgumentParser(description="Extract the NVN2 shader blocks of an XC1 DE romfs.")
    ap.add_argument("--romfs", action="append", required=True, help="a romfs folder (repeat for the DLC romfs)")
    ap.add_argument("--out", default="", help="folder for code/ctrl pairs and manifest.tsv (required unless --programs-only)")
    ap.add_argument("--programs", default="", help="optional output path for paired MPRPRG01 programs.bin")
    ap.add_argument("--programs-only", action="store_true", help="only write --programs without writing code/ctrl blocks")
    ap.add_argument("--known", default="", help="results.tsv of a cache, or a folder of code_*.bin, for a coverage line")
    ap.add_argument("--jobs", type=int, default=0)
    a = ap.parse_args(argv)

    if a.programs_only and not a.programs:
        print("ERROR: --programs-only requires --programs", file=sys.stderr)
        return 2
    if not a.programs_only and not a.out:
        print("ERROR: --out is required unless --programs-only is set", file=sys.stderr)
        return 2

    roots = [r for r in a.romfs if os.path.isdir(r)]
    if not roots:
        print("ERROR: none of the --romfs folders exists", file=sys.stderr)
        return 2
    files = list(candidates(roots))
    if not files:
        print("ERROR: no candidate files under the romfs folders", file=sys.stderr)
        return 3
    if not a.programs_only:
        os.makedirs(a.out, exist_ok=True)
    known = load_known(a.known)
    print("files to scan: %d   known ids: %d" % (len(files), len(known)), flush=True)

    stat = collections.Counter()
    seen = set()
    rows = []
    prog_by_file = []
    lock = threading.Lock()
    t0 = time.time()
    state = {"done": 0, "mark": 2000}

    def scan(idx_path):
        idx, path = idx_path
        local = []
        local_progs = []
        groups = 0
        ndsr = 0
        for data in blobs(path):
            g, nr, _nb, entries, progs = ee.parse_record(data)
            groups += g
            ndsr += nr
            local.extend(entries)
            if progs:
                local_progs.extend(progs)
        fresh = []
        with lock:
            stat["groups"] += groups
            stat["ndsr"] += ndsr
            stat["blocks"] += len(local)
            if local_progs:
                prog_by_file.append((idx, local_progs))
            for seq, (code, ctrl, h, row) in enumerate(local):
                if h in seen:
                    continue
                seen.add(h)
                if not a.programs_only:
                    fresh.append((h, code, ctrl))
                    rows.append(((idx, seq), row))
            state["done"] += 1
            if state["done"] >= state["mark"]:
                print("  %d/%d files  %.0fs  distinct=%d" % (state["done"], len(files), time.time() - t0, len(seen)), flush=True)
                state["mark"] += 2000
        for h, code, ctrl in fresh:
            with open(os.path.join(a.out, "code_%s.bin" % h), "wb") as g:
                g.write(code)
            with open(os.path.join(a.out, "ctrl_%s.bin" % h), "wb") as g:
                g.write(ctrl)

    workers = a.jobs if a.jobs > 0 else min(12, max(2, os.cpu_count() or 4))
    with ThreadPoolExecutor(max_workers=workers) as ex:
        list(ex.map(scan, list(enumerate(files))))

    if not a.programs_only:
        rows.sort(key=lambda item: item[0])
        with open(os.path.join(a.out, "manifest.tsv"), "w", encoding="utf-8", newline="\n") as man:
            man.write(ee.MANIFEST_COLUMNS)
            for _, row in rows:
                man.write(row)

    prog_list = []
    if a.programs:
        prog_seen = set()
        prog_by_file.sort(key=lambda item: item[0])
        for _, progs in prog_by_file:
            for triple in progs:
                if triple not in prog_seen:
                    prog_seen.add(triple)
                    prog_list.append(triple)
        if prog_list:
            ee.write_programs_bin(a.programs, prog_list)

    print("done %.0fs" % (time.time() - t0))
    print("  groups   : %d   ndsr containers: %d" % (stat["groups"], stat["ndsr"]))
    print("  blocks   : %d   distinct: %d%s" % (stat["blocks"], len(seen), "" if a.programs_only else "   -> %s" % a.out))
    if a.programs:
        print("  programs : %d paired (vs, fs, gs)   -> %s" % (len(prog_list), a.programs))
    if known:
        hit = len(known & seen)
        print("  coverage : %d of %d shaders a real session asked for are in this scan (%.1f%%)"
              % (hit, len(known), 100.0 * hit / len(known)))
        miss = sorted(known - seen)
        if miss:
            print("  not found: %d (built by the game at run time, or outside the scanned files)" % len(miss))
    if not seen:
        print("ERROR: no shader block found: is --romfs the game's romfs?", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
