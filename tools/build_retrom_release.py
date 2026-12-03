#!/usr/bin/env python3
"""Build and verify immutable system3 browser release assets and deterministic GPL-2.0 corresponding source."""
from __future__ import annotations

import hashlib
import json
import os
import re
import subprocess
import sys
import tarfile
from pathlib import Path

from build_retrom_candidate import ROOT, digest, git, main as build_candidate

ASSETS = (
    "system3-bridge.mjs",
    "system3.js",
    "system3.wasm",
    "font.ttf",
    "COPYING",
    "FONT-OFL.txt",
    "THIRD-PARTY-NOTICES.md",
)
SOURCE_ARCHIVE = "system3-source.tar.gz"
REPOSITORY = "https://github.com/retrom-project/system3-sdl2"
MAINTENANCE_BRANCH = "retrom/gf29b13658a2b"
BASELINE = "f29b13658a2bcd4ba5b85f890a575bd36b1a5b72"
YMFM_BASELINE = "10c72f79bea3e0ab66af32d4295519aa17e6ea0f"
ADAPTER_ABI = "system3-host-v1"
TAG_PATTERN = r"retrom-core-gf29b13658a2b-r[1-9][0-9]*(-rc\.[1-9][0-9]*)?"
SOURCE_COMMITS = {
    "engine": BASELINE,
    "library": YMFM_BASELINE,
}
BUILD_TOOLCHAIN = {
    "emsdk": "6.0.9",
    "node": "24.15.0",
    "esbuild": "0.27.0",
}


def verify(output: Path) -> None:
    metadata = json.loads((output / "rpg-runtime-release.json").read_text(encoding="utf-8"))
    expected = set(ASSETS) | {SOURCE_ARCHIVE, "rpg-runtime-release.json"}
    if {p.name for p in output.iterdir()} != expected:
        raise ValueError("SYSTEM3_RELEASE_FILE_SET_INVALID")
    if (
        metadata["schemaVersion"] != 1
        or metadata["repository"] != REPOSITORY
        or not re.fullmatch(TAG_PATTERN, metadata["tag"])
        or metadata["adapterAbi"] != ADAPTER_ABI
        or metadata["sourceCommits"] != SOURCE_COMMITS
    ):
        raise ValueError("SYSTEM3_RELEASE_IDENTITY_INVALID")
    rows = metadata["files"] + [metadata["sourceArchive"]]
    if (
        len(rows) != len(ASSETS) + 1
        or {r["filename"] for r in rows} != expected - {"rpg-runtime-release.json"}
    ):
        raise ValueError("SYSTEM3_RELEASE_MANIFEST_INVALID")
    for row in rows:
        path = output / row["filename"]
        if path.stat().st_size != row["sizeBytes"] or digest(path) != row["sha256"]:
            raise ValueError("SYSTEM3_RELEASE_HASH_MISMATCH: " + row["filename"])
    with tarfile.open(output / SOURCE_ARCHIVE) as archive:
        names = archive.getnames()
        if (
            len(names) != len(set(names))
            or any(
                ".." in Path(name).parts
                or name.startswith("/")
                or not name.startswith("system3-sdl2/")
                or name.lower().endswith((".ttf", ".otf", ".sf2", ".sf3"))
                for name in names
            )
        ):
            raise ValueError("SYSTEM3_SOURCE_ARCHIVE_INVALID")
        identity = json.load(archive.extractfile("system3-sdl2/.retrom-source.json"))
        rows_digest = hashlib.sha256(
            json.dumps(identity["rows"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()
        ).hexdigest()
        if identity["commit"] != metadata["commit"] or rows_digest != metadata["sourceTreeSha256"]:
            raise ValueError("SYSTEM3_SOURCE_IDENTITY_MISMATCH")
        for required in (
            "CMakeLists.txt",
            "COPYING.txt",
            "RETROM.md",
            "AGENTS.md",
            "retrom-fork.json",
            "platform/retrom/package-lock.json",
            "tools/build_retrom_candidate.py",
            "tools/build_retrom_release.py",
            ".github/rpg-runtime/build-candidate.sh",
            "deps/ymfm/src/ymfm.h",
        ):
            if "system3-sdl2/" + required not in names:
                raise ValueError("SYSTEM3_REBUILD_INPUT_MISSING: " + required)
    print(
        json.dumps(
            {
                "verified": True,
                "tag": metadata["tag"],
                "commit": metadata["commit"],
                "sourceArchiveSha256": metadata["sourceArchive"]["sha256"],
            }
        )
    )


def main() -> None:
    output = Path(sys.argv[1]).resolve()
    if sys.argv[2:] == ["--verify"]:
        verify(output)
        return
    tag = sys.argv[2]
    if git("status", "--porcelain"):
        raise ValueError("SYSTEM3_CLEAN_SOURCE_REQUIRED")
    if not re.fullmatch(TAG_PATTERN, tag):
        raise ValueError("SYSTEM3_RELEASE_TAG_INVALID")
    subprocess.run(["git", "merge-base", "--is-ancestor", BASELINE, "HEAD"], cwd=ROOT, check=True)
    if "--check" not in sys.argv:
        reference = os.environ.get("RETROM_RELEASE_TAG_REF", "refs/tags/" + tag)
        if reference not in ("refs/tags/" + tag, "refs/retrom-release/" + tag):
            raise ValueError("SYSTEM3_RELEASE_TAG_REF_INVALID")
        if git("cat-file", "-t", reference) != "tag" or git("rev-list", "-n", "1", reference) != git("rev-parse", "HEAD"):
            raise ValueError("SYSTEM3_ANNOTATED_TAG_REQUIRED")
        subprocess.run(["git", "merge-base", "--is-ancestor", "HEAD", MAINTENANCE_BRANCH], cwd=ROOT, check=True)
    sys.argv = [sys.argv[0], str(output)]
    build_candidate()
    candidate = json.loads((output / "retrom-core-candidate.json").read_text(encoding="utf-8"))
    (output / "retrom-core-candidate.json").unlink()
    row = lambda name: {"filename": name, "sizeBytes": (output / name).stat().st_size, "sha256": digest(output / name)}
    metadata = {
        "schemaVersion": 1,
        "repository": REPOSITORY,
        "tag": tag,
        "commit": candidate["commit"],
        "adapterAbi": candidate["adapterAbi"],
        "sourceCommits": SOURCE_COMMITS,
        "sourceTreeSha256": candidate["sourceTreeSha256"],
        "files": [row(name) for name in ASSETS],
        "sourceArchive": row(SOURCE_ARCHIVE),
        "build": BUILD_TOOLCHAIN,
    }
    (output / "rpg-runtime-release.json").write_text(
        json.dumps(metadata, sort_keys=True, indent=2) + "\n", encoding="utf-8"
    )
    verify(output)


if __name__ == "__main__":
    main()
