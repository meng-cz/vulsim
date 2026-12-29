"""Build a generated RTL driver repeatedly to check compiler selection and caching."""
import os
from pathlib import Path
import subprocess
import tempfile

from cxx import compiler

ROOT = Path(__file__).resolve().parents[2]


def check(work, backend):
    out = work / backend
    flags = ["--circt"] if backend == "circt" else []
    subprocess.run([ROOT / "build/vulrtlgen", "-m", ROOT / "regression/smoke/Main.utb",
                    *flags, "-o", out], check=True, stdout=subprocess.DEVNULL)
    default = work / "clang++-18"
    custom = work / "tool chain" / 'custom "$cxx"'
    custom.parent.mkdir(exist_ok=True)
    for path in (default, custom):
        path.write_text("""#!/bin/sh
case " $* " in
  *" -c "*) echo "$0 compile" >> "$CALLS" ;;
  *) echo "$0 link" >> "$CALLS"
     if [ "${FAIL_LINK:-}" = 1 ]; then exit 42; fi ;;
esac
exec "$DRIVER" "$@"
""")
        path.chmod(0o755)

    calls = work / "calls"
    env = dict(os.environ, DRIVER=compiler(), CALLS=str(calls),
               PATH=f"{work}:{os.environ['PATH']}", CXX="false", LINK="false",
               MAKEFLAGS="-j1 CXX=false LINK=false OPT_FAST=-O0 OPT_GLOBAL=-O0")
    env.pop("VUL_CXX", None)
    env.pop("VULCOMP_DRIVER_MODE", None)

    def run(expect=None, failure=False, **overrides):
        calls.write_text("")
        result = subprocess.run([out / "run.sh"], cwd=work, env={**env, **overrides},
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        assert bool(result.returncode) == failure, result.stdout[-3000:]
        seen = set(calls.read_text().splitlines())
        wanted = {f"{expect} compile", f"{expect} link"} if expect else set()
        assert seen == wanted, (seen, wanted)
        return result.stdout

    relative = str(custom.relative_to(work))
    run(default)
    run(VUL_CXX="")
    run(custom, VUL_CXX=relative)
    run(VUL_CXX=relative)
    custom.touch()
    run(custom, VUL_CXX=relative)
    run(default, failure=True, FAIL_LINK="1")
    run(custom, VUL_CXX=relative)
    assert "VUL_CXX" in run(failure=True, VUL_CXX="clang++-18 -O0")
    run(VUL_CXX="missing", VULCOMP_DRIVER_MODE="run")
    print(f"PASS {backend} compiler selection, linking and cache invalidation", flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="vul-cxx-") as tmp:
        check(Path(tmp), "rtl")
        if os.environ.get("VUL_REGRESSION_CIRCT") != "0":
            check(Path(tmp), "circt")
