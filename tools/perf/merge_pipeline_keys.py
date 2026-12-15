#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Merge pipeline key files (NXPKEYS2) into one, keeping the order the keys were first used.

The runtime records every pipeline a draw had to create in pipeline_keys.bin and builds the recorded ones ahead at the
next start (third_party/fefw-recomp/runtime/src/gfx/nvn/nvn_prewarm.cpp). config/pipeline_keys.seed is such a file made
from play runs. A player who reaches a place the seed never saw pays 0.3-1.5 s per new pipeline on the render thread.
Feeding the seed with the files of more play runs moves those builds to the background.

    py tools/perf/merge_pipeline_keys.py --out merged.seed config/pipeline_keys.seed run1.bin run2.bin
    py tools/perf/merge_pipeline_keys.py --stats config/pipeline_keys.seed run1.bin

File layout: 8 bytes magic "NXPKEYS2", u32 size of the plain key bytes (the runtime's kRestBytes), u32 pad, then
records of 24 + 8 + size bytes (3 shader hashes, the usampler mask, the key bytes). Two records are the same key when
all their bytes are equal (the runtime's own digest hashes the same bytes).
"""
import argparse
import pathlib
import struct
import sys

MAGIC = b"NXPKEYS2"
HEADER = 16
FIXED = 32   # 3 x u64 shader hashes + u64 usampler mask


def read_keys(path):
    """(rest_size, [record bytes]) of one key file; raises ValueError when it is not a key file."""
    data = pathlib.Path(path).read_bytes()
    if len(data) < HEADER or data[:8] != MAGIC:
        raise ValueError("%s is not an NXPKEYS2 file" % path)
    size = struct.unpack_from("<I", data, 8)[0]
    rec = FIXED + size
    body = len(data) - HEADER
    # a run killed while appending leaves a torn last record: the runtime ignores it, so do we
    n = body // rec
    return size, [data[HEADER + i * rec:HEADER + (i + 1) * rec] for i in range(n)]


def merge(paths):
    """Union of the files in order: the first file's keys first, then what each next file adds, in its own order.

    Returns (size, records, per_file) with per_file = [(path, total, new)].
    """
    size = None
    seen = set()
    out = []
    per_file = []
    for p in paths:
        s, recs = read_keys(p)
        if size is None:
            size = s
        elif s != size:
            raise ValueError("%s has a key size of %d, the first file has %d (another build's layout)" % (p, s, size))
        new = 0
        for r in recs:
            if r in seen:
                continue
            seen.add(r)
            out.append(r)
            new += 1
        per_file.append((str(p), len(recs), new))
    return size, out, per_file


def write_keys(path, size, recs):
    with open(path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<II", size, 0))
        for r in recs:
            f.write(r)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("files", nargs="+", help="key files, the base (the current seed) first")
    ap.add_argument("--out", help="write the merged file here (without it only the statistics are printed)")
    ap.add_argument("--stats", action="store_true", help="print what each file adds (default when --out is absent)")
    args = ap.parse_args(argv)
    try:
        size, recs, per_file = merge(args.files)
    except (OSError, ValueError) as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    for p, total, new in per_file:
        print("%-60s %6d keys, %6d new" % (p, total, new))
    print("merged: %d keys (%d bytes)" % (len(recs), HEADER + len(recs) * (FIXED + size)))
    if args.out:
        write_keys(args.out, size, recs)
        print("wrote %s" % args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
