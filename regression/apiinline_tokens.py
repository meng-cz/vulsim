"""Check the C++20 raw lexer, AST fallback and inlining cache."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
subprocess.run([ROOT / "build/apiinline_tokens"], check=True)
