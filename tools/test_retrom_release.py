"""Unit tests validating system3-sdl2 fork metadata and release manifest consistency."""
from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

import build_retrom_release as release

ROOT = Path(__file__).resolve().parents[1]


class RetromReleaseMetadataTest(unittest.TestCase):
    def test_fork_metadata_matches_release_script(self):
        fork = json.loads((ROOT / "retrom-fork.json").read_text(encoding="utf-8"))
        self.assertEqual(fork["schemaVersion"], 1)
        self.assertEqual(fork["forkRepository"], release.REPOSITORY)
        self.assertEqual(fork["defaultBranch"], release.MAINTENANCE_BRANCH)
        self.assertEqual(fork["adapterAbi"], release.ADAPTER_ABI)
        self.assertEqual(fork["releaseTagPattern"], f"^{release.TAG_PATTERN}$")
        self.assertEqual(
            fork["releaseAssets"],
            [*release.ASSETS, release.SOURCE_ARCHIVE, "rpg-runtime-release.json"],
        )
        upstreams = {entry["role"]: entry["commit"] for entry in fork["upstreams"]}
        self.assertEqual(upstreams, release.SOURCE_COMMITS)

    def test_tag_pattern(self):
        self.assertIsNotNone(re.fullmatch(release.TAG_PATTERN, "retrom-core-gf29b13658a2b-r1"))
        self.assertIsNotNone(re.fullmatch(release.TAG_PATTERN, "retrom-core-gf29b13658a2b-r12-rc.1"))
        self.assertIsNone(re.fullmatch(release.TAG_PATTERN, "retrom-core-gf29b13658a2b-r0"))
        self.assertIsNone(re.fullmatch(release.TAG_PATTERN, "v1.0.0"))


if __name__ == "__main__":
    unittest.main()
