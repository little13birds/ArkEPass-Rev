import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

BUILD_SCRIPT = Path("<repo>/tools/passport_sim/build_sd_img.py")


class BuildSdImgTest(unittest.TestCase):
    def test_fat32_lfn_and_nested_dirs(self):
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "sd"
            img = Path(td) / "sd.img"
            (src / "assets" / "25阿米娅生日皮形态一").mkdir(parents=True)
            (src / "music" / "nested").mkdir(parents=True)
            payload_cjk = b"ARKNIGHTS_TEST_DATA_" * 512
            payload_empty = b""
            (src / "assets" / "25阿米娅生日皮形态一" / "loop.mp4").write_bytes(payload_cjk)
            (src / "music" / "nested" / "测试音频_01.flac").write_bytes(b"FLAC_TEST")
            (src / "empty.txt").write_bytes(payload_empty)

            rc = subprocess.run(
                [sys.executable, str(BUILD_SCRIPT), str(src), str(img)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(rc.returncode, 0, msg=rc.stdout + rc.stderr)
            self.assertTrue(img.exists())

            data = img.read_bytes()
            self.assertGreater(len(data), 1024 * 1024)
            # Check FAT32 boot signature and signature string
            self.assertEqual(data[510:512], b"\x55\xAA")
            self.assertEqual(data[82:90], b"FAT32   ")
            # Confirm UTF-16LE CJK LFN fragments exist in image directory tables
            self.assertIn("阿米".encode("utf-16le"), data)
            self.assertIn("测试".encode("utf-16le"), data)
            # Confirm payload bytes landed intact
            self.assertIn(b"ARKNIGHTS_TEST_DATA_", data)
            self.assertIn(b"FLAC_TEST", data)


if __name__ == "__main__":
    unittest.main()
