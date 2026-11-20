from pathlib import Path
import os
import re
import subprocess
import tempfile
import unittest


class TextureUploadPixels(unittest.TestCase):
    def test_morton_decode_matches_scalar_addressing(self):
        tests = Path(__file__).resolve().parent
        video = tests.parent
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "morton"
            subprocess.run([os.environ.get("CC", "cc"), "-std=gnu17", "-O2",
                            "-fsanitize=address,undefined", "-I", video, "-I", video.parents[1]/"include",
                            tests/"test_texture_morton.c", video/"rsx_texture_layout.c", "-o", binary], check=True)
            subprocess.run([binary], check=True)

    def test_bytes_lifetime_and_allocation(self):
        tests = Path(__file__).resolve().parent
        video = tests.parent
        source = (video / "rsx_draw_engine.c").read_text()
        helper = re.search(r"static const u8\* eng_texture_upload_pixels\(.*?\n\}", source, re.S)
        self.assertIsNotNone(helper)
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work / "production.inc").write_text(helper.group())
            binary = work / "verify"
            subprocess.run([os.environ.get("CC", "cc"), "-std=gnu17", "-O2", "-D__SWITCH__",
                            "-fsanitize=address,undefined", "-I", work, "-I", video,
                            "-I", video.parents[1]/"include", tests/"test_texture_upload_pixels.c",
                            video/"rsx_texture_layout.c", "-o", binary], check=True)
            subprocess.run([binary], check=True)


if __name__ == "__main__":
    unittest.main()
