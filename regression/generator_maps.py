"""Check MAP family declaration diagnostics in both generators."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CASES = [
    ("SET(t, uint8_t, read_ports=0)", "read_ports and write_ports"),
    ("MAP(t, uint8_t, bool, write_ports=-1)", "read_ports and write_ports"),
    ("SYNCSET(t, uint8_t, write_ports=0)", "read_ports and write_ports"),
    ("SYNCMAP(t, uint8_t, bool, read_ports=2-3)", "read_ports and write_ports"),
    ("SYNCMAP(t, uint8_t, bool, read_ports=2, read_ports=1)", "more than once"),
    ("SET(t, uint8_t, ways=0)", "ways and sets"),
    ("MAP(t, uint8_t, bool, sets=-1)", "ways and sets"),
    ("SYNCSET(t, uint8_t, policy=unknown)", "policy"),
    ("SYNCMAP(t, uint8_t, bool, mode=unknown)", "mode"),
    ("SET(t, uint8_t, mode=read_first)", "unknown attribute"),
    ("SET(t, Tag)", "KeyHash"),
    ("MAP(t, Tag, bool, KeyHash(Tag, key))", "KeyHash"),
    ("MAP(t, Tag, bool, KeyHash(float, key.x))", "KeyHash"),
    ("SYNCSET(t, Tag, KeyHash(Int<0>, key.x))", "KeyHash"),
    ("SYNCSET(t, Tag, KeyHash(uint8_t, key.x;))", "single-line"),
    ("SYNCMAP(t, Tag, bool, KeyHash(uint8_t, key.x +\n 1))", "single-line"),
    ("MAP(t, Tag, bool, KeyHash(uint8_t))", "KeyHash"),
    ("SET(t, Tag, KeyHash(uint8_t, key.x), KeyHash(uint8_t, key.x))", "duplicate"),
]

with tempfile.TemporaryDirectory(prefix="vul-maps-") as tmp:
    path = Path(tmp)
    (path / "header.uh").write_text("#pragma once\n")
    main = path / "Main.utb"
    main.write_text('TOP("./Top.vul");\nPROJECT(".");\nSIMULATION() { sim_nextcycle(); }\n')
    for declaration, expected in CASES:
        (path / "Top.vul").write_text("STRUCT(Tag) { uint8_t x; };\n" + declaration + ";\n")
        for tool in ["vulsimgen", "vulrtlgen"]:
            result = subprocess.run([ROOT / "build" / tool, "-m", main, "-f", "-o", path / "out"],
                                    cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if not result.returncode or expected not in result.stdout:
                raise AssertionError(f"{tool}: {declaration}\n{result.stdout}")
    # Template bounds are checked when the generated C++ or RTLZZ logic is compiled.
    for method, args in [("readnext", "<2>(0)"), ("writenext", "<1>(1, 3)")]:
        (path / "Top.vul").write_text(
            "SYNCMAP(t, uint8_t, uint8_t, read_ports=2, write_ports=1);\n"
            f"TICK_IMPL() {{ t.{method}{args}; }}\n")
        for tool in ["vulsimgen", "vulrtlgen"]:
            out = path / "out"
            result = subprocess.run([ROOT / "build" / tool, "-m", main, "-f", "-o", out],
                                    cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if tool == "vulsimgen":
                result.check_returncode()
                compiler = shlex.split(os.environ.get("CXX", "c++"))
                result = subprocess.run(compiler + ["-std=c++20", "-I.", "-fsyntax-only", "main.cpp"],
                                        cwd=out, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if not result.returncode or method not in result.stdout:
                raise AssertionError(f"{tool}: expected invalid {method} port\n{result.stdout}")
print("MAP declaration and port diagnostics passed")
