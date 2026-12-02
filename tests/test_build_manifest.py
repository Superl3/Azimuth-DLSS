import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from write_build_manifest import DLLS, SDK_COMMITS, verify_package, write_manifest


class BuildManifest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.package = Path(self.temp.name)
        for name in DLLS:
            (self.package / name).write_bytes((name + " synthetic CI fixture").encode())
        (self.package / "azimuth_owned_play.ini").write_text("[Play]\nEnabled=0\n")

    def write(self):
        return write_manifest(self.package, "a" * 40, "b" * 40, SDK_COMMITS.copy(), "123", "1")

    def test_each_binary_uses_current_checkout_not_old_ngx_ci(self):
        result = self.write()
        self.assertEqual(verify_package(self.package), result)
        self.assertEqual({x["source_commit"] for x in result["binaries"].values()}, {"a" * 40})
        self.assertEqual(result["binaries"]["dxgi.dll"]["install_as_existing_reshade_front"], "dxgi-dlaa.dll")
        self.assertEqual(result["hardware_validation"]["race_cutscene"], "NOT_RUN")
        self.assertFalse(result["runtime_dlls_bundled"])

    def test_changed_binary_rejected(self):
        self.write()
        (self.package / "dxgi.dll").write_bytes(b"other build")
        with self.assertRaises(ValueError): verify_package(self.package)

    def test_missing_sidecar_rejected(self):
        (self.package / "azimuth_streamline_live.dll").unlink()
        with self.assertRaises(ValueError): self.write()

    def test_stale_binary_provenance_rejected(self):
        self.write()
        p = self.package / "BUILD-MANIFEST.json"
        m = json.loads(p.read_text())
        m["binaries"]["dxgi.dll"]["source_commit"] = "c" * 40
        p.write_text(json.dumps(m))
        with self.assertRaises(ValueError): verify_package(self.package)

    def test_extra_file_and_duplicate_digest_rejected(self):
        self.write()
        extra = self.package / "extra.dll"
        extra.write_bytes(b"unexpected")
        with self.assertRaises(ValueError): verify_package(self.package)
        extra.unlink()
        sums = self.package / "SHA256SUMS"
        with sums.open("a") as f: f.write(sums.read_text().splitlines()[0] + "\n")
        with self.assertRaises(ValueError): verify_package(self.package)

    def test_source_and_sdk_revisions_are_required(self):
        with self.assertRaises(ValueError):
            write_manifest(self.package, "2668207", "b" * 40, SDK_COMMITS)
        with self.assertRaises(ValueError):
            write_manifest(self.package, "a" * 40, "b" * 40, {"Streamline": "latest"})


if __name__ == "__main__": unittest.main()
