from pathlib import Path
import os
import subprocess
import tempfile
import unittest


class ChangedTextureSlots(unittest.TestCase):
    def test_decoded_records_match_full_refresh(self):
        tests = Path(__file__).resolve().parent
        with tempfile.TemporaryDirectory(prefix="rsx-textures-") as temporary:
            binary = Path(temporary) / "replay"
            subprocess.run([
                os.environ.get("CC", "cc"), "-std=gnu17", "-O2",
                "-fsanitize=address,undefined", "-I", tests.parents[2] / "include",
                tests / "test_changed_texture_slots.c", "-o", binary,
            ], check=True)
            subprocess.run([binary], check=True)


if __name__ == "__main__":
    unittest.main()
