"""Check instance lifetimes across repeated successful and failed parses."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
subprocess.run([ROOT / "build/instance_lifetime", ROOT / "regression/array"], check=True)
