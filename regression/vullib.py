"""Run standalone C++ library tests and compare native SV against the runtime."""
import os
from pathlib import Path
import resource
import signal
import subprocess
import tempfile

from tools.cxx import compiler, verilator_env

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "regression/vullib"
LIB = ROOT / "build/vullib"
FULL = os.environ.get("VUL_REGRESSION_LEVEL", "full") == "full"


def cpp_case(work, source, release=False):
    mode = "release" if release else "debug"
    exe = work / (source.stem + "-" + mode)
    print(f"[vullib] {exe.name}", flush=True)
    subprocess.run([compiler(), "-std=c++20", "-O2", "-DNDEBUG" if release else "-UNDEBUG",
                    "-I", LIB, source, "-o", exe], cwd=work, check=True, timeout=180)
    subprocess.run([exe], cwd=work, check=True, timeout=60)
    if source.stem == "storage_write_contract" and not release:
        for violation in ("single_dup", "multi_dup_same_port", "array_dup_same_cell_same_port"):
            result = subprocess.run([exe, violation], cwd=work, stderr=subprocess.PIPE,
                                    text=True, timeout=10)
            if result.returncode != -signal.SIGABRT or "once per cycle" not in result.stderr:
                raise RuntimeError(f"{violation}: expected duplicate write assertion, "
                                   f"got {result.returncode} {result.stderr}")
            print(f"PASS rejected {violation}", flush=True)


def compare_rtl(work):
    rtl = TESTS / "rtl"
    obj = work / "obj"
    (work / "rom.hex").write_text("83 01 f4 a5 27 40 00 ff\n")
    print("[vullib] C++ and SystemVerilog cycle comparison", flush=True)
    subprocess.run(["verilator", "--cc", "--exe", "--build", "--assert", "--top-module", "Components",
                    "--Mdir", obj, "-CFLAGS", "-std=c++20", "-CFLAGS", "-I" + str(LIB),
                    rtl / "Components.sv", *sorted(LIB.rglob("*.sv")), rtl / "compare.cpp"],
                   cwd=work, env=verilator_env(), check=True, timeout=240)
    subprocess.run([obj / "VComponents"], cwd=work, check=True, timeout=60)


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix="vul-library-") as tmp:
        work = Path(tmp)
        cpp = TESTS / "cpp"
        sources = sorted(cpp.glob("*.cpp")) if FULL else [cpp / "sim_paths.cpp"]
        for source in sources:
            cpp_case(work, source)
            if source.stem in ("sim_paths", "ram_ub_stress"):
                cpp_case(work, source, release=True)
        if FULL:
            compare_rtl(work)


if __name__ == "__main__":
    main()
