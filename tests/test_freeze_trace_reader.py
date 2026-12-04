import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from read_freeze_trace import HEADER, ENTRY, snapshot, KINDS


def fixture():
    buf = bytearray(HEADER.size + ENTRY.size * (256 + 8192))
    HEADER.pack_into(buf, 0, b"AZFREEZ1", 1, ENTRY.size, 256, 8192, 123, 0, 1000, 15, 10, 2)
    return buf


def put(buf, slot, state, ident, kind, begin, end):
    ENTRY.pack_into(buf, HEADER.size + ENTRY.size * slot, state, kind, 7, 0,
                    ident, begin, end, 11, 12, 13, 14, 15, 16, 17)


class FreezeTraceReader(unittest.TestCase):
    def test_active_and_completion(self):
        b = fixture()
        put(b, 0, 2, 1, 13, 10, 0)
        put(b, 256, 2, 3, 4, 20, 40)
        put(b, 257, 2, 4, 5, 21, 30)
        put(b, 3, 1, 5, 9, 19, 0)
        r = snapshot(b, now_qpc=100)
        self.assertEqual(r["outstanding"][0]["kind"], "PRESENT")
        self.assertEqual(r["outstanding"][0]["age_ms"], 90)
        self.assertEqual(r["recent"][0]["kind"], "QUEUE_SIGNAL")
        self.assertEqual(r["recent"][0]["duration_ms"], 20)
        self.assertEqual(r["dropped"], 2)
        self.assertEqual(r["unstable_rows"], 1)

    def test_duplicate_and_malformed(self):
        b = fixture()
        put(b, 0, 2, 1, 4, 10, 0)
        put(b, 256, 2, 1, 4, 10, 12)
        put(b, 257, 2, 2, 4, 10, 9)
        r = snapshot(b)
        self.assertEqual(r["outstanding"], [])
        self.assertEqual(len(r["recent"]), 1)
        with self.assertRaises(ValueError):
            snapshot(b[:-1])
        b[0] = 0
        with self.assertRaises(ValueError):
            snapshot(b)

    def test_kind_abi_is_in_order(self):
        import re
        text = (Path(__file__).resolve().parents[1] / "src/freeze_trace_api.h").read_text()
        enum = text.split("enum {", 1)[1].split("};", 1)[0]
        self.assertEqual(re.findall(r"AZFT_([A-Z0-9_]+)", enum), KINDS[1:])


if __name__ == "__main__":
    unittest.main()
