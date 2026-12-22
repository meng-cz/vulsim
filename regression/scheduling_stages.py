"""Run the scheduling stages against in-memory clock and transaction graphs."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
subprocess.run([ROOT / "build/scheduling_stages"], check=True)
