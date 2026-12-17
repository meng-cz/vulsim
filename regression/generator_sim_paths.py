#!/usr/bin/env python3
"""Check the per-port handshake guard and runtime semantics without timing."""
import os
from pathlib import Path
import resource
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
tools = ROOT / "build"
cxx = shlex.split(os.environ.get("CXX", "c++"))
with tempfile.TemporaryDirectory(prefix="sim-paths-") as folder:
    case = Path(folder)
    out = case / "model"
    # A rejected handshake still consumes that index's call for the cycle.
    (case / "header.uh").write_text("#pragma once\n#include <defhelper.hpp>\n")
    (case / "Top.vul").write_text("""
#include "header.uh"
SERVICE(step, dims=[2], handshake=true, ready=(x != 0), ARG(uint32_t) x) {}
""")
    (case / "Main.utb").write_text("""
#include <run.hpp>
#include "header.uh"
TOP("Top.vul");
PROJECT(".");
REQUEST(step, dims=[2], handshake=true, ARG(uint32_t) x);
SIMULATION() {
    sim_reset();
    step<1>(0);
    step<1>(1);
}
""")
    subprocess.run([tools / "vulsimgen", "-m", case / "Main.utb", "-o", out], check=True)
    subprocess.run([*cxx, "-std=c++20", "-O0", "-UNDEBUG", "-I", out,
                    out / "main.cpp", "-o", case / "debug"], check=True)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    result = subprocess.run([case / "debug"], stderr=subprocess.PIPE, text=True, timeout=30)
    if result.returncode == 0 or "Top::step" not in result.stderr or "may only be called once per cycle" not in result.stderr:
        raise AssertionError(result.stderr)
    for mode in ("-UNDEBUG", "-DNDEBUG"):
        subprocess.run([*cxx, "-std=c++20", "-O2", mode, "-I", tools / "vullib",
                        ROOT / "vullib/test/sim_paths.cpp", "-o", case / "runtime"], check=True)
        subprocess.run([case / "runtime"], check=True, timeout=30)
