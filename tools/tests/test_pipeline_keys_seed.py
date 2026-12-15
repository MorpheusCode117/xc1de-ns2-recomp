#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for the pipeline key seed: a player's pipeline_keys.bin gets the seed's new keys appended."""
import importlib.util
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SIZE = 8   # a small plain-key size is enough: the layout is magic, u32 size, u32 pad, records of 32 + size bytes


def load(name, rel):
    spec = importlib.util.spec_from_file_location(name, ROOT / rel)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def rec(n):
    return n.to_bytes(8, "little") + bytes(24) + bytes([n]) * SIZE


def keyfile(path, nums, size=SIZE, tail=b""):
    path.write_bytes(b"NXPKEYS2" + size.to_bytes(4, "little") + bytes(4) + b"".join(rec(n) for n in nums) + tail)


class SeedMergeTest(unittest.TestCase):
    def setUp(self):
        self.setup = load("xc1de_setup", "tools/setup/xc1de_setup.py")
        self.tmp = pathlib.Path(tempfile.mkdtemp())
        self.addCleanup(lambda: __import__("shutil").rmtree(self.tmp, ignore_errors=True))
        self.install = self.tmp / "install"
        self.repo = self.tmp / "repo"
        (self.repo / "config").mkdir(parents=True)
        self.install.mkdir()

    def nums(self, path):
        return [r[0] for r in self.setup.read_pipeline_keys(path)[1]]

    def test_a_fresh_install_gets_the_seed_as_it_is(self):
        keyfile(self.repo / "config" / "pipeline_keys.seed", [1, 2, 3])
        self.assertEqual(self.setup.seed_pipeline_keys(self.install, self.repo), 3)
        self.assertEqual((self.install / "pipeline_keys.bin").read_bytes(), (self.repo / "config" / "pipeline_keys.seed").read_bytes())

    def test_an_existing_file_keeps_its_keys_and_order_and_gains_the_missing_ones(self):
        keyfile(self.repo / "config" / "pipeline_keys.seed", [1, 2, 3, 4])
        keyfile(self.install / "pipeline_keys.bin", [3, 9, 1])
        self.assertEqual(self.setup.seed_pipeline_keys(self.install, self.repo), 2)
        self.assertEqual(self.nums(self.install / "pipeline_keys.bin"), [3, 9, 1, 2, 4])

    def test_a_second_run_changes_nothing(self):
        keyfile(self.repo / "config" / "pipeline_keys.seed", [1, 2])
        keyfile(self.install / "pipeline_keys.bin", [2])
        self.setup.seed_pipeline_keys(self.install, self.repo)
        before = (self.install / "pipeline_keys.bin").read_bytes()
        self.assertEqual(self.setup.seed_pipeline_keys(self.install, self.repo), 0)
        self.assertEqual((self.install / "pipeline_keys.bin").read_bytes(), before)

    def test_a_torn_last_record_is_dropped_not_kept_in_the_middle(self):
        keyfile(self.repo / "config" / "pipeline_keys.seed", [5])
        keyfile(self.install / "pipeline_keys.bin", [1], tail=b"\x07" * 11)
        self.assertEqual(self.setup.seed_pipeline_keys(self.install, self.repo), 1)
        self.assertEqual(self.nums(self.install / "pipeline_keys.bin"), [1, 5])

    def test_another_layout_or_garbage_is_left_alone(self):
        keyfile(self.repo / "config" / "pipeline_keys.seed", [1])
        keyfile(self.install / "pipeline_keys.bin", [2], size=SIZE + 8)
        before = (self.install / "pipeline_keys.bin").read_bytes()
        self.assertEqual(self.setup.seed_pipeline_keys(self.install, self.repo), 0)
        self.assertEqual((self.install / "pipeline_keys.bin").read_bytes(), before)
        (self.install / "pipeline_keys.bin").write_bytes(b"not a key file")
        self.assertEqual(self.setup.seed_pipeline_keys(self.install, self.repo), 0)
        self.assertEqual((self.install / "pipeline_keys.bin").read_bytes(), b"not a key file")

    def test_the_merge_tool_and_the_setup_agree(self):
        tool = load("merge_pipeline_keys", "tools/perf/merge_pipeline_keys.py")
        a, b = self.tmp / "a.bin", self.tmp / "b.bin"
        keyfile(a, [1, 2, 3])
        keyfile(b, [3, 4, 2, 5])
        size, recs, per_file = tool.merge([a, b])
        self.assertEqual(size, SIZE)
        self.assertEqual([r[0] for r in recs], [1, 2, 3, 4, 5])
        self.assertEqual([(t, n) for _, t, n in per_file], [(3, 3), (4, 2)])
        out = self.tmp / "out.bin"
        tool.write_keys(out, size, recs)
        self.assertEqual(self.nums(out), [1, 2, 3, 4, 5])


if __name__ == "__main__":
    unittest.main()
