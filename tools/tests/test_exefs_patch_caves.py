"""Tests for code-cave segment padding growth in tools/mods/exefs_patch.py."""
from __future__ import annotations

import hashlib
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mods"))

import exefs_patch  # noqa: E402


def _make_nso(text: bytes, rodata: bytes, data: bytes, ro_moff: int = 0x2000, data_moff: int = 0x4000) -> bytes:
    hdr = bytearray(exefs_patch.NSO_HDR_SIZE)
    hdr[:4] = exefs_patch.NSO_MAGIC
    # Uncompressed segments with hash checks enabled (bits 3..5)
    struct.pack_into("<I", hdr, 0x0C, 0x38)
    cursor = exefs_patch.NSO_HDR_SIZE
    out = bytearray(hdr)
    for i, ((ho, cso), (moff, seg)) in enumerate(
        zip(((0x10, 0x60), (0x20, 0x64), (0x30, 0x68)), ((0x0, text), (ro_moff, rodata), (data_moff, data)))
    ):
        struct.pack_into("<III", out, ho, cursor, moff, len(seg))
        struct.pack_into("<I", out, cso, len(seg))
        out[0xA0 + i * 0x20 : 0xC0 + i * 0x20] = hashlib.sha256(seg).digest()
        out.extend(seg)
        cursor += len(seg)
    return bytes(out)


class ExefsPatchCodeCaveTests(unittest.TestCase):
    def test_code_cave_grows_text_into_page_padding(self) -> None:
        # .text is 0x1790 bytes (page_end = 0x2000), .rodata starts at 0x2000.
        nso = _make_nso(b"\x11" * 0x1790, b"\x22" * 0x100, b"\x33" * 0x100, ro_moff=0x2000, data_moff=0x3000)
        cave = b"\xDE\xAD\xBE\xEF" * 4
        # NSO offset = 0x100 + mem_off -> targets 0x1790..0x17A0 (past .text dsize, inside page padding)
        patched = exefs_patch.patch_nso_bytes(nso, [(0x100 + 0x1790, cave)], "cave-mod")

        t_foff, t_moff, t_dsize = struct.unpack_from("<III", patched, 0x10)
        self.assertEqual(t_moff, 0)
        self.assertEqual(t_dsize, 0x17A0)
        seg = patched[t_foff : t_foff + t_dsize]
        self.assertEqual(seg[0x1790:0x17A0], cave)
        self.assertEqual(patched[0xA0:0xC0], hashlib.sha256(seg).digest())

    def test_rejects_patch_crossing_into_next_segment(self) -> None:
        nso = _make_nso(b"\x11" * 0x1790, b"\x22" * 0x100, b"\x33" * 0x100, ro_moff=0x2000, data_moff=0x3000)
        # Spans 0x1FF8..0x2008 across the .text/.rodata boundary
        with self.assertRaises(ValueError):
            exefs_patch.patch_nso_bytes(nso, [(0x100 + 0x1FF8, b"\x00" * 16)], "bad-mod")


if __name__ == "__main__":
    unittest.main()
