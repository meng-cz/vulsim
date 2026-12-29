#!/usr/bin/env python3
"""Check incremental simulation builds by counting real compiler invocations."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from tools.cxx import compiler


ROOT = Path(__file__).resolve().parents[1]


with tempfile.TemporaryDirectory(prefix="vul-build-") as folder:
    work = Path(folder)
    project = work / "input"
    shutil.copytree(ROOT / "example/component_relay", project)
    main = (project / "Main.utb").rename(project / "Main's test.utb")
    main.write_text("#include <vector>\n" + main.read_text())
    out = work / "model with spaces"
    default = work / "clang++-18"
    override = work / "compiler's path"
    log = work / "calls"
    env = dict(os.environ, REAL_CXX=compiler(), CALLS=str(log), CXX="invalid-cmake-compiler",
               PATH=f"{work}:{os.environ['PATH']}")
    env.pop("VUL_CXX", None)
    for wrapper in (default, override):
        wrapper.write_text('''#!/bin/bash
echo "$0 $*" >> "$CALLS"
exec "$REAL_CXX" "$@"
''')
        wrapper.chmod(0o755)

    def check(calls, *args, code=0, expected="", force=False):
        log.write_text("")
        proc = subprocess.run(args or [out / "run.sh"], cwd=work, text=True,
                              env=env | {"VULSIM_REBUILD": "1" if force else "0"},
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        assert proc.returncode == code and expected in proc.stdout, proc.stdout
        records = log.read_text().splitlines()
        assert len(records) == calls, (proc.stdout, records)
        selected = override if env.get("VUL_CXX") else default
        assert all(line.startswith(str(selected) + " ") for line in records), records
        return proc.stdout

    # Preprocessing and component validation change directories internally.
    env["VUL_CXX"] = str(override)
    check(1, ROOT / "build/vulsimgen", "-m", main, "-C", ROOT / "example-component",
          "-l", ROOT / "vullib", "-o", out)
    assert " -E " in log.read_text()
    check(1, ROOT / "build/vulcomp-core", "validate", "FIFO", "-C", ROOT / "example-component")
    assert " -fsyntax-only " in log.read_text()
    del env["VUL_CXX"]
    check(3, "bash", out / "debug.sh")
    assert "-fsanitize=address,undefined,leak" in log.read_text()
    assert (out / (main.stem + "_debug")).is_file()

    # Use a small main with a transitive include. Keep the actual component
    # source and source list so a change to either translation unit is visible.
    (out / "main.cpp").write_text(r'''
#include <cstdio>
#include "components/OffsetRelay/sim/relay_math.hpp"
#include "config.hpp"
int main(int argc, char **argv) {
    std::printf("result=%u arg=%s\n", offset_relay::add(VALUE, 1), argc > 1 ? argv[1] : "");
    return argc > 2 ? 19 : 0;
}
''')
    (out / "config.hpp").write_text('#include "nested value.hpp"\n')
    header = out / "nested value.hpp"
    header.write_text("#define VALUE 11\n")
    component = out / "components/OffsetRelay/sim/relay_math.cpp"

    check(3, "bash", "-c", 'source "$1" && test "$PWD" = "$2"', "_", out / "build.sh", work)
    check(0, out / "run.sh", "two words", expected="result=12 arg=two words")
    check(0, "bash", "-c", 'source "$1" arg fail', "_", out / "run.sh", code=19)
    header.write_text("#define VALUE 17\n")
    check(2, expected="result=18")
    component.write_text(component.read_text().replace("value + increment", "value + increment + 1"))
    check(2, expected="result=19")

    # A stale program must never run after a failed build.
    header.unlink()
    assert "result=" not in check(1, code=1, expected=header.name)
    header.write_text("#define VALUE 20\n")
    check(2, expected="result=22")
    saved = component.read_text()
    component.write_text("")  # Force a link failure with an old executable present.
    build = out / "build.sh"
    check(2, "bash", "-c", 'if source "$1"; then exit 2; else exit $?; fi', "_", build, code=1)
    assert "result=" not in check(1, code=1)
    component.write_text(saved)
    check(2, expected="result=22")
    binary = out / main.stem
    binary.write_text("#!/bin/bash\necho stale\n")
    check(1, expected="result=22")
    build.write_text(build.read_text().replace("-O2", "-O0"))
    check(3, expected="result=22")
    default.touch()
    check(3, expected="result=22")
    check(3, force=True)
    env["VUL_CXX"] = "missing compiler"
    assert "result=" not in check(0, code=127, expected="missing compiler")
    env["VUL_CXX"] = str(override)
    check(3, expected="result=22")
    check(0, expected="result=22")
    for mode in ("release", "debug"):
        check(3, "bash", out / f"{mode}.sh")
        check(0, "bash", out / f"{mode}.sh")
    env["VUL_CXX"] = ""
    check(3, expected="result=22")
    check(0, expected="result=22")
    (work / "make").write_text("#!/bin/bash\nexit 127\n")
    (work / "make").chmod(0o755)
    check(1, expected="result=22")  # Fall back to the original one-shot build.
