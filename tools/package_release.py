#!/usr/bin/env python3
"""Create a minimal player artifact from an exact, verified CI package."""
import argparse
import os
import shutil
import tempfile
from pathlib import Path
from write_build_manifest import DLLS, git, verify_package, write_manifest

PLAYER_FILES = {
    "release/README.txt": "README.txt",
    "release/VERSION.txt": "VERSION.txt",
    "release/azimuth_controls.ini": "azimuth_controls.ini",
    "release/azimuth_sr.ini": "azimuth_sr.ini",
    "release/azimuth_owned_play.ini": "azimuth_owned_play.ini",
    "release/Manage-AzimuthMod.ps1": "Manage-AzimuthMod.ps1",
    "docs/INSTALL.md": "INSTALL.md",
    "docs/CONFIGURATION.md": "CONFIGURATION.md",
    "docs/RELEASE_CHECKLIST.md": "RELEASE_CHECKLIST.md",
    "docs/FH2_RACE_MOTION_TRACE.md": "FH2_RACE_MOTION_TRACE.md",
    "docs/FH2_INTEGRATION_STATUS.md": "FH2_INTEGRATION_STATUS.md",
    "docs/FH2_SR_COST_AUDIT.md": "FH2_SR_COST_AUDIT.md",
    "CHANGELOG.md": "CHANGELOG.md",
    "LICENSE": "LICENSE",
    "LICENSE-NVIDIA-DLSS.txt": "LICENSE-NVIDIA-DLSS.txt",
    "LICENSE-RENDERDOC.txt": "LICENSE-RENDERDOC.txt",
}

def package_candidate(source, target, root, expected_commit):
    m = verify_package(source)
    if m["source_commit"] != expected_commit:
        raise ValueError("source artifact commit mismatch")
    if target.exists():
        raise ValueError("target already exists; use a fresh directory")
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as td:
        stage = Path(td) / "player"
        stage.mkdir()
        for name in DLLS:
            shutil.copyfile(source / name, stage / name)
        for path, name in PLAYER_FILES.items():
            shutil.copyfile(root / path, stage / name)
        (stage / "commit.txt").write_text(expected_commit + "\n", encoding="ascii")
        ci = m["github_actions"]
        write_manifest(stage, expected_commit, m["source_tree"], m["sdk_source_commits"],
                       ci["run_id"], ci["run_attempt"])
        result = verify_package(stage)
        required = set(DLLS) | set(PLAYER_FILES.values()) | {"commit.txt"}
        if set(result["files"]) != required:
            raise ValueError("unexpected player payload")
        os.replace(stage, target)
    return verify_package(target)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("target", type=Path)
    p.add_argument("--expected-commit", required=True)
    args = p.parse_args()
    root = Path(__file__).resolve().parents[1]
    if git(root, "rev-parse", "HEAD") != args.expected_commit or git(root, "diff", "HEAD", "--name-only"):
        raise ValueError("checkout does not match expected clean commit")
    source = verify_package(args.source)
    if source["source_tree"] != git(root, "rev-parse", "HEAD^{tree}"):
        raise ValueError("source artifact tree does not match checkout")
    m = package_candidate(args.source, args.target, root, args.expected_commit)
    print(f"PASS player package commit={m['source_commit']} files={len(m['files'])}")

if __name__ == "__main__":
    main()
