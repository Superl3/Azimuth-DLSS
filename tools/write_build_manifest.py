#!/usr/bin/env python3
"""Write or verify per-file provenance for one checked-out FH2 CI build."""
import argparse
import hashlib
import json
import os
import re
import subprocess
from datetime import datetime, timezone
from pathlib import Path

DLLS = {
    "dxgi.dll": "dxgi-dlaa.dll",
    "azimuth_ngx.dll": "azimuth_ngx.dll",
    "azimuth_streamline_live.dll": "azimuth_streamline_live.dll",
}
OUTPUTS = {"BUILD-MANIFEST.json", "SHA256SUMS"}
SDK_COMMITS = {
    "DLSS": "9981c6350dc58c0ce21f024fd65e31e851c31689",
    "Streamline": "2122257e0fce486f91b385aa63b9a09b0a34b363",
}


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def payload_files(package):
    files = {}
    for path in sorted(package.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"symlink is not a package payload: {path}")
        if path.is_file():
            name = path.relative_to(package).as_posix()
            if name not in OUTPUTS:
                files[name] = {"bytes": path.stat().st_size, "sha256": digest(path)}
    for name in DLLS:
        if name not in files or not files[name]["bytes"]:
            raise ValueError(f"required built DLL is missing or empty: {name}")
    return files


def write_manifest(package, commit, tree, sdk_commits, run_id=None, run_attempt=None):
    if not re.fullmatch(r"[0-9a-f]{40}", commit) or not re.fullmatch(r"[0-9a-f]{40}", tree):
        raise ValueError("source commit and tree must be full lowercase Git SHAs")
    if sdk_commits != SDK_COMMITS:
        raise ValueError("the package was not built with the pinned SDK source revisions")
    files = payload_files(package)
    manifest = {
        "schema": 1,
        "repository": "Superl3/Azimuth-DLSS",
        "source_commit": commit,
        "source_tree": tree,
        "created_utc": datetime.now(timezone.utc).isoformat(),
        "github_actions": {"run_id": run_id, "run_attempt": run_attempt},
        "sdk_source_commits": sdk_commits,
        "binaries": {
            name: {"source_commit": commit, "install_as_existing_reshade_front": target,
                   **files[name]} for name, target in DLLS.items()
        },
        "files": files,
        "runtime_dlls_bundled": False,
        "hardware_validation": {"FH2": "NOT_RUN", "race_cutscene": "NOT_RUN"},
        "installation_note": (
            "For the existing ReShade-front direct installation, map packaged dxgi.dll "
            "to dxgi-dlaa.dll. Preserve the front dxgi.dll, the existing enabled INI, "
            "NVIDIA runtimes and NR/MFG addons. The shipped INI is a disabled template."
        ),
    }
    manifest_path = package / "BUILD-MANIFEST.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    sums = {name: entry["sha256"] for name, entry in files.items()}
    sums[manifest_path.name] = digest(manifest_path)
    (package / "SHA256SUMS").write_text(
        "".join(f"{sha}  {name}\n" for name, sha in sorted(sums.items())), encoding="utf-8")
    return manifest


def verify_package(package):
    manifest = json.loads((package / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
    actual = payload_files(package)
    if manifest.get("schema") != 1 or manifest.get("files") != actual:
        raise ValueError("payload inventory, sizes or hashes do not match the manifest")
    commit = manifest.get("source_commit", "")
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("manifest source commit is invalid")
    if not re.fullmatch(r"[0-9a-f]{40}", manifest.get("source_tree", "")) or manifest.get("sdk_source_commits") != SDK_COMMITS:
        raise ValueError("manifest source tree or SDK revisions are invalid")
    for name, install_as in DLLS.items():
        expected = {"source_commit": commit, "install_as_existing_reshade_front": install_as,
                    **actual[name]}
        if manifest.get("binaries", {}).get(name) != expected:
            raise ValueError(f"binary provenance mismatch: {name}")
    expected = {name: info["sha256"] for name, info in actual.items()}
    expected["BUILD-MANIFEST.json"] = digest(package / "BUILD-MANIFEST.json")
    observed = {}
    for row in (package / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
        sha, name = row.split("  ", 1)
        if name in observed:
            raise ValueError(f"duplicate digest entry: {name}")
        observed[name] = sha
    if expected != observed:
        raise ValueError("SHA256SUMS does not match this exact package")
    return manifest


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args], text=True).strip()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("package", type=Path)
    p.add_argument("--source-root", type=Path, default=Path(__file__).resolve().parents[1])
    p.add_argument("--expected-commit")
    p.add_argument("--verify", action="store_true")
    args = p.parse_args()
    if args.verify:
        result = verify_package(args.package)
        if args.expected_commit and args.expected_commit != result["source_commit"]:
            raise ValueError("package source does not match the requested commit")
    else:
        commit = git(args.source_root, "rev-parse", "HEAD")
        if args.expected_commit and args.expected_commit != commit:
            raise ValueError("checked-out source does not match the requested CI commit")
        if git(args.source_root, "diff", "HEAD", "--name-only"):
            raise ValueError("tracked sources changed after checkout; cannot claim HEAD provenance")
        tree = git(args.source_root, "rev-parse", "HEAD^{tree}")
        sdks = {name: git(args.source_root / "third_party" / name, "rev-parse", "HEAD")
                for name in SDK_COMMITS}
        result = write_manifest(args.package, commit, tree, sdks,
                                os.environ.get("GITHUB_RUN_ID"), os.environ.get("GITHUB_RUN_ATTEMPT"))
        verify_package(args.package)
    print(json.dumps({"source_commit": result["source_commit"],
                      "files_verified": len(result["files"]), "FH2_runtime": "NOT_RUN"}))


if __name__ == "__main__":
    main()
