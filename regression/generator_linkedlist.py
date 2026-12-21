"""LINKEDLIST declaration errors and compile-time limits on per-end ports."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ["vulsimgen", "vulrtlgen"]
INVALID = [
    ("0", "depth"),
    ("4, read_ports=0", "positive total"),
    ("4, head_write_ports=0, tail_write_ports=0", "positive total"),
    ("4, tail_read_ports=-1", "nonnegative"),
    ("4, write_ports=-3, head_write_ports=1, tail_write_ports=1", "nonnegative"),
    ("4, head_mode=unknown", "read_first or write_first"),
    ("4, tail_mode=unknown", "read_first or write_first"),
    ("4, mode=bad, tail_mode=read_first, head_mode=read_first", "read_first or write_first"),
    ("4, end_priority=unknown", "head_first or tail_first"),
    ("4, head_read_ports=2, head_read_ports=1", "more than once"),
    ("4, head_read_port=1", "unknown attribute"),
]


def run(command, cwd=ROOT):
    return subprocess.run(command, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


with tempfile.TemporaryDirectory(prefix="vul-linkedlist-") as tmp:
    path = Path(tmp)
    (path / "header.uh").write_text("#pragma once\n")
    top = path / "Top.vul"
    main = path / "Main.utb"
    main.write_text('TOP("./Top.vul");\nPROJECT(".");\nSIMULATION() { sim_nextcycle(); }\n')
    out = path / "out"
    for tool in TOOLS:
        generate = [ROOT / "build" / tool, "-m", main, "-f", "-o", out]
        for args, expected in INVALID:
            top.write_text(f"LINKEDLIST(jobs, uint32_t, {args});\n")
            result = run(generate)
            if not result.returncode or expected not in result.stdout:
                raise AssertionError(f"{tool}: {args}\n{result.stdout}")

        # Disabled ends and indices beyond an enabled group fail at compile time.
        for method in ["peek_tail_next", "push_head_next", "head_value", "tail_accepted"]:
            index = 0 if "next" in method else 2
            arg = "1" if method == "push_head_next" else ""
            top.write_text("LINKEDLIST(jobs, uint32_t, 4, read_ports=2, write_ports=2, "
                           "tail_read_ports=0, head_write_ports=0);\n"
                           f"TICK_IMPL() {{ jobs.{method}<{index}>({arg}); }}\n")
            result = run(generate)
            if tool == "vulsimgen":
                result.check_returncode()
                compiler = shlex.split(os.environ.get("CXX", "c++"))
                result = run(compiler + ["-std=c++20", "-I.", "-fsyntax-only", "main.cpp"], out)
            if not result.returncode or method not in result.stdout:
                raise AssertionError(f"{tool}: expected failure for {method}\n{result.stdout}")
print("LINKEDLIST declaration and port diagnostics passed")
