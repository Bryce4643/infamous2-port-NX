import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class IndexStaging(unittest.TestCase):
    def test_reuse_and_retirement(self):
        source = Path(__file__).with_suffix(".c")
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / "index-stage"
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall",
                            "-Wextra", "-Werror", "-fsanitize=address,undefined",
                            "-D__SWITCH__", "-DVK_INDEX_MIRROR_BYTES=128", str(source),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
