"""No-game check of the recompiler's lifted-code helper headers (third_party/fefw-recomp/recomp/include/nxrecomp).

The packed-SSE single-precision NEON forms, v_dup, v_ext and the FRSQRTE table are compared bit for bit with the
element-by-element code of the same headers (v_*_ref, recip_sqrt_estimate_loop) on random and special inputs (NaN,
infinity, denormals, signed zero): neon_helpers_check.cpp, built here with whatever C++ compiler is at hand (NXH_CXX, the
repo's zig, clang++, g++), once with FMA3 and once without. Without a compiler the tests skip.

When a pinned nxrecomp checkout (third_party/nxrecomp, or NXRECOMP_INCLUDE) is present, the same program built against its
headers must give the same digest as against these: the faster helpers return the pinned ones' bytes. Skipped when it is absent.
"""
from __future__ import annotations

import os
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
INCLUDE = ROOT / "third_party" / "fefw-recomp" / "recomp" / "include"
PINNED = Path(os.environ.get("NXRECOMP_INCLUDE", "") or ROOT / "third_party" / "nxrecomp" / "recomp" / "include")
ITERATIONS = "3000"


def find_compiler():
    """(argv prefix, flags for the FMA3 build, flags for the build without it) or None."""
    env = os.environ.get("NXH_CXX")
    if env:
        return [env], ["-mfma"], ["-mno-fma"]
    for zig in (ROOT / "tools" / "build" / "zig" / "zig.exe", ROOT / "tools" / "build" / "zig" / "zig"):
        if zig.is_file():
            pre = [str(zig), "c++", "-target", "x86_64-windows-gnu"]
            return pre, ["-mcpu=x86_64_v2+fma"], ["-mcpu=x86_64_v2"]
    for name in ("clang++", "g++"):
        exe = shutil.which(name)
        if exe:
            return [exe], ["-mfma", "-msse4.2"], ["-mno-fma", "-msse4.2"]
    return None


def build_and_run(tmp, tag, include, flags, extra=()):
    cc = find_compiler()
    exe = Path(tmp) / (tag + (".exe" if os.name == "nt" else ""))
    argv = cc[0] + ["-std=c++20", "-O1", "-w", *flags, *extra, "-I" + str(include), str(HERE / "neon_helpers_check.cpp"), "-o", str(exe)]
    built = subprocess.run(argv, capture_output=True, text=True, errors="replace")
    if built.returncode != 0:
        raise AssertionError("compile failed: %s\n%s" % (" ".join(argv), built.stderr[-2000:]))
    ran = subprocess.run([str(exe), ITERATIONS], capture_output=True, text=True, errors="replace", timeout=300)
    return ran.returncode, ran.stdout


@unittest.skipUnless(platform.machine().lower() in ("amd64", "x86_64"), "the packed forms are x86-64 only")
@unittest.skipUnless(find_compiler(), "no C++ compiler (set NXH_CXX, or have zig / clang++ / g++)")
class HelperHeaderTests(unittest.TestCase):
    def test_fast_forms_match_the_reference_with_fma(self):
        with tempfile.TemporaryDirectory() as tmp:
            rc, out = build_and_run(tmp, "chk_fma", INCLUDE, find_compiler()[1])
        self.assertEqual(rc, 0, out)
        self.assertTrue(out.startswith("ok "), out)

    def test_fast_forms_match_the_reference_without_fma(self):
        with tempfile.TemporaryDirectory() as tmp:
            rc, out = build_and_run(tmp, "chk_nofma", INCLUDE, find_compiler()[2])
        self.assertEqual(rc, 0, out)
        self.assertTrue(out.startswith("ok "), out)

    @unittest.skipUnless((PINNED / "nxrecomp" / "neon.h").is_file(), "the pinned nxrecomp headers are not present")
    def test_pinned_headers_give_the_same_bytes(self):
        flags = find_compiler()[1]
        with tempfile.TemporaryDirectory() as tmp:
            rc, ours = build_and_run(tmp, "dig_ours", INCLUDE, flags, ["-DNXH_NO_REF"])
            self.assertEqual(rc, 0, ours)
            rc, pinned = build_and_run(tmp, "dig_pinned", PINNED, flags, ["-DNXH_NO_REF"])
            self.assertEqual(rc, 0, pinned)
        self.assertTrue(ours.startswith("digest "), ours)
        self.assertEqual(ours, pinned)


if __name__ == "__main__":
    unittest.main()
