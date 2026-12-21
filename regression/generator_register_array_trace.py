"""Check wildcard and indexed register traces in generated C++."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def check_vcd(path, selected):
    names, values = {}, {}
    tick = 0

    def check_sample():
        assert values == {f"flags[{bit}]": ((tick - 1) >> bit) & 1 for bit in selected}, (tick, values)

    for raw in path.read_text().splitlines():
        line = raw.strip()
        if line.startswith("$var "):
            _, _, width, code, name, *_ = line.split()
            assert width == "1" and code not in names
            names[code] = name
        elif line.startswith("#"):
            # VCD omits timestamps with no changes to the selected bit.
            next_tick = int(line[1:])
            assert tick < next_tick <= 16
            while tick < next_tick:
                if tick:
                    check_sample()
                tick += 1
        elif tick and line and not line.startswith("$"):
            values[names[line[1:]]] = int(line[0])
    assert tick and len(names) == len(selected)
    while tick <= 16:
        check_sample()
        tick += 1


def run():
    with tempfile.TemporaryDirectory(prefix="register-trace-") as tmp:
        for pattern, selected in (("*.flags", (0, 1)), ("*.flags[1]", (1,))):
            out = Path(tmp) / f"sim{len(selected)}"
            subprocess.run([ROOT / "build/vulsimgen", "-l", ROOT / "vullib", "-m",
                            ROOT / "regression/trace_register_array/Main.utb",
                            "--trace", pattern, "-o", out], check=True)
            compiler = shlex.split(os.environ.get("CXX", "c++"))
            subprocess.run([*compiler, "-std=c++20", "-I.", "main.cpp", "-o", "probe"],
                           cwd=out, check=True)
            subprocess.run([out / "probe"], cwd=out, check=True)
            check_vcd(out / "trace.vcd", selected)


if __name__ == "__main__":
    run()
