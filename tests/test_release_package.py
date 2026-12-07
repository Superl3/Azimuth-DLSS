import sys
import tempfile
import unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
from package_release import PLAYER_FILES, package_candidate
from write_build_manifest import DLLS, SDK_COMMITS, write_manifest, verify_package
class PlayerPackage(unittest.TestCase):
    def test_minimal_and_commit_bound(self):
        with tempfile.TemporaryDirectory() as d:
            source=Path(d)/"source";source.mkdir()
            for name in DLLS:
                (source/name).write_bytes(b"fake test DLL "+name.encode())
            for name in ("azimuth_fg_replay.exe","azimuth_streamline_live.pdb","nvngx_dlss.dll"):
                (source/name).write_bytes(b"excluded test marker")
            c="a"*40
            write_manifest(source,c,"b"*40,SDK_COMMITS,"1","1")
            target=Path(d)/"player"
            with self.assertRaises(ValueError):
                package_candidate(source,target,ROOT,"c"*40)
            self.assertFalse(target.exists())
            m=package_candidate(source,target,ROOT,c)
            self.assertEqual(set(m["files"]),set(DLLS)|set(PLAYER_FILES.values())|{"commit.txt"})
            self.assertFalse(m["runtime_dlls_bundled"])
            self.assertEqual(verify_package(target)["source_commit"],c)
            for name in ("nvngx_dlss.dll","azimuth_fg_replay.exe","azimuth_streamline_live.pdb"):
                self.assertFalse((target/name).exists())
            with self.assertRaises(ValueError):
                package_candidate(source,target,ROOT,c)
if __name__=="__main__":unittest.main()
