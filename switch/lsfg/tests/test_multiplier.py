from pathlib import Path
import subprocess
import tempfile
import unittest


class OutputSequence(unittest.TestCase):
    def test_order_and_partial_failure(self):
        source = Path(__file__).with_name("multiplier.cpp")
        with tempfile.TemporaryDirectory() as temp:
            executable = Path(temp) / "sequence"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            str(source), "-o", str(executable)], check=True)
            subprocess.run([executable], check=True)
