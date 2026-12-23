"""tools/lap_area.py: the areas for laps and power modes against partitions.csv."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import lap_area  # noqa: E402

SOURCE = (ROOT / "src/lap_flash.cpp").read_text()
TABLE = (ROOT / "partitions.csv").read_text()


class Area(unittest.TestCase):
    def test_ours(self):
        self.assertEqual(lap_area.problems(SOURCE, TABLE), [])

    def test_moved(self):
        for start, size, wrong in (("0x3DF000", "0x20000", "ota_1"), ("0x3E0000", "0x21000", "past the end"),
                                   ("0x1FF000", "0x1000", "ota_0"), ("0x8000", "0x1000", "table"), ("0x9000", "0x1000", "nvs")):
            source = SOURCE.replace("kFrom = 0x3E0000", f"kFrom = {start}").replace("kSize = 0x20000", f"kSize = {size}")
            self.assertIn(wrong, " ".join(lap_area.problems(source, TABLE)))

    def test_modes_moved(self):
        for start, size, wrong in (("0x11000", "0xE000", "phy_init"), ("0x12000", "0xF000", "ota_0"), ("0x3E0000", "0x4000", "the laps")):
            source = SOURCE.replace("kModesFrom = 0x12000", f"kModesFrom = {start}").replace("kModesSize = 0xE000", f"kModesSize = {size}")
            self.assertIn(wrong, " ".join(lap_area.problems(source, TABLE)))

    def test_a_larger_slot(self):
        self.assertTrue(lap_area.problems(SOURCE, TABLE.replace("0x200000, 0x1E0000", "0x200000, 0x1F0000")))


if __name__ == "__main__":
    unittest.main()
