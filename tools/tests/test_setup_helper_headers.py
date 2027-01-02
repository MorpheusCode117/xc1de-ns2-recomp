"""Tests for the helper headers tools/setup/xc1de_setup.py compiles the lifted game code with."""
from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "setup"))

import xc1de_setup as setup  # noqa: E402


class HelperHeaderTests(unittest.TestCase):
    def make_repo(self, fefw: bool, pinned: bool) -> Path:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        repo = Path(tmp.name)
        if fefw:
            d = repo / "third_party" / "fefw-recomp" / "recomp" / "include" / "nxrecomp"
            d.mkdir(parents=True)
            (d / "cxx.h").write_text("// fefw\n", encoding="utf-8")
        if pinned:
            d = repo / "third_party" / "nxrecomp" / "recomp" / "include" / "nxrecomp"
            d.mkdir(parents=True)
            (d / "cxx.h").write_text("// pinned\n", encoding="utf-8")
        return repo

    def test_prefers_the_runtimes_recompiler_headers(self):
        repo = self.make_repo(fefw=True, pinned=True)
        self.assertEqual(setup.helper_include(repo), repo / "third_party" / "fefw-recomp" / "recomp" / "include")

    def test_a_package_uses_the_nxrecomp_path(self):
        repo = self.make_repo(fefw=False, pinned=True)
        self.assertEqual(setup.helper_include(repo), repo / "third_party" / "nxrecomp" / "recomp" / "include")

    def test_hash_follows_header_contents(self):
        repo = self.make_repo(fefw=True, pinned=False)
        before = setup.helper_headers_hash(repo)
        self.assertEqual(before, setup.helper_headers_hash(repo))
        (setup.helper_include(repo) / "nxrecomp" / "neon.h").write_text("// new helper\n", encoding="utf-8")
        self.assertNotEqual(before, setup.helper_headers_hash(repo))



class BuildScriptHashParityTests(unittest.TestCase):
    """build.ps1 and build-release.ps1 key their object caches on Get-HelperHeadersHash: it must equal helper_headers_hash()."""
    def test_powershell_hash_equals_python_hash(self):
        import re, shutil, subprocess
        ps = shutil.which("powershell") or shutil.which("pwsh")
        if not ps:
            self.skipTest("no PowerShell")
        repo = Path(setup.__file__).resolve().parents[2]
        for script in ("build.ps1", "build-release.ps1"):
            text = (repo / "tools" / "build" / script).read_text(encoding="utf-8")
            fn = re.search(r"(?s)function Get-HelperHeadersHash.*?\r?\n\}\r?\n", text)
            self.assertIsNotNone(fn, script)
            inc = setup.helper_include(repo)
            out = subprocess.run([ps, "-NoProfile", "-Command", fn.group(0) + "\nGet-HelperHeadersHash '%s'" % inc],
                                 capture_output=True, text=True, timeout=60).stdout.strip()
            self.assertEqual(out, setup.helper_headers_hash(repo), script)



if __name__ == "__main__":
    unittest.main()
