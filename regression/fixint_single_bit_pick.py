"""Compile and run dynamic slice access on a one-bit Int."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="vul-fixint-pick-") as directory:
    executable = Path(directory) / "probe"
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    subprocess.run([*compiler, "-std=c++20", "-I", root / "vullib",
                    Path(__file__).with_suffix(".cpp"), "-o", executable], check=True)
    subprocess.run([executable], check=True)
