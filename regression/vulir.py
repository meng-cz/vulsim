"""In-memory VULIR and VulCPP must produce the same RTL."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from tools.cxx import compiler, compiler_env

ROOT = Path(__file__).resolve().parents[1]


def run(tool, *args):
    result = subprocess.run([ROOT / "build" / tool, *args], cwd=ROOT, env=compiler_env(), text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        print(result.stdout[-4000:])
        result.check_returncode()


def renamed_journals(work):
    circt = os.getenv("VUL_REGRESSION_CIRCT", "1") != "0"
    run("vulir_rename", work, "1" if circt else "0")
    clean = {k: v for k, v in compiler_env().items() if k not in ("VUL_RECORD", "VUL_CHECK", "VUL_REPLAY")}
    for name, commits in (("prodcon", 20), ("array", 14)):
        events = work / name / "events.tsv"
        for route in ["before", "sim", "rtl"] + (["circt"] if circt else []):
            env = dict(clean)
            env["VUL_RECORD" if route == "before" else "VUL_CHECK"] = str(events)
            proc = subprocess.run([work / name / route / "run.sh"], cwd=ROOT, env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if proc.returncode:
                raise AssertionError(f"{name} {route} failed\n{proc.stdout[-4000:]}")
            lines = proc.stdout.splitlines()
            if name == "prodcon":
                assert [s for s in lines if "Output:" in s] == [f"{2*i}: Output: {i*(i-1)}" for i in range(10)]
            else:
                assert "renamed array PASS" in lines
            assert sum("commit" in line for line in events.read_text().splitlines()) == commits
            print("X01", name, route, commits, "commits PASS", flush=True)


def simulate(work, name, *flags):
    out = work / name
    run("vulsimgen", "--journal", "-m", ROOT / "example" / name / "Main.utb", "-o", out, *flags)
    subprocess.run([compiler(), "-std=c++20", "-O0", "main.cpp", "-I.", "-o", "Main"], cwd=out, check=True)
    events = out / "events.tsv"
    output = subprocess.check_output([out / "Main"], cwd=out, text=True,
                                     env=dict(os.environ, VUL_RECORD=str(events)))
    return output.splitlines(), events.read_text().splitlines()


def component_library(root):
    # The selected implementation and its private module have different
    # local resources with the same basename. Neither has a debug path.
    for name in ("StepCounter", "AsyncRelay"):
        shutil.copytree(ROOT / "example-component" / name, root / name)
    pkg = root / "StepCounter"
    manifest = pkg / "manifest.json"
    data = json.loads(manifest.read_text())
    sim = pkg / "sim"
    local = sim / "private"
    local.mkdir()
    (sim / "Accumulator.vul").rename(local / "Accumulator.vul")
    for source in (sim / "Counting.vul", local / "Accumulator.vul"):
        (source.parent / "table.hex").write_text("01\n02\n" if source.parent == sim else "03\n04\n")
        source.write_text("ROM(coeff, 8, 2, init=table.hex);\n" + source.read_text())
    data["simulation"][1]["files"] = ["sim/private/Accumulator.vul", "sim/table.hex", "sim/private/table.hex"]
    manifest.write_text(json.dumps(data))


def rtl(output):
    # RTLzz source annotations refer to the generated C++ file.
    return (output / "top.sv").read_bytes().replace(bytes(output / "top.logic.cpp"), b"top.logic.cpp")


with tempfile.TemporaryDirectory(prefix="vulir-") as tmp:
    work = Path(tmp)
    header = work / "header"
    header.mkdir()
    (header / "common.uh").write_text("CONFIG(BASE, 7);\n")
    (header / "bits.uh").write_text('#include "common.uh"\nCONFIG(BITS, BASE+1);\n')
    source = work / "Counter.vul"
    source.write_text("""PARAMETER(WIDTH, 8);
REGISTER(value, Int<WIDTH>) {value = 0;}
TICK_IMPL() {value.setnext(value.get() + 1);}
QUERY(readValue, Int<WIDTH>) {return value.get();}
""")
    symbolic = work / "Symbolic.vul"
    symbolic.write_text("""
/*计🙂*/PARAMETER(WIDTH, UNBOUND + 1);
WHEN(false) { CHILD_INSTANCE(Missing, child); }
""", encoding="utf-8")
    run("vulir_editor")
    renamed_journals(work / "rename")
    run("vulir_reader", symbolic)
    component_library(work / "library")
    run("vulir_tests", work)
    run("vulir_native", work)
    run("vulir_project", work)
    for name in ("returned-sim", "returned-rtl"):
        out = work / name
        result = subprocess.run([out / "run.sh"], cwd=out, env=compiler_env(), text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode or "VULIR counter 254 255 0 1" not in result.stdout.splitlines():
            raise AssertionError(f"{name} failed to reproduce counter wraparound\n{result.stdout[-4000:]}")
    run("vulrtlgen", "-t", source, "-o", work / "text")
    native = rtl(work / "default")
    for equivalent in ("text", "renamed"):
        if native != rtl(work / equivalent):
            raise AssertionError(f"Counter RTL differs for {equivalent}")
    wide = (work / "wide/top.sv").read_bytes()
    if b"[7:0] readValue__query__" not in native or b"[12:0] readValue__query__" not in wide:
        raise AssertionError("Counter RTL output width was not rebound")

    lines, journal = simulate(work, "prodcon")
    if (sum("commit" in line for line in journal) != 20 or
            [line for line in lines if "Output:" in line] != [f"{2*i}: Output: {i*(i-1)}" for i in range(10)]):
        raise AssertionError("prodcon commits or ready/valid timing changed")
    lines, _ = simulate(work, "mixed_arg_resp_order", "-t", ROOT / "example/mixed_arg_resp_order/Top.vul")
    if "mixed output: 33" not in lines:
        raise AssertionError("mixed transaction arguments or response order changed")
print("VULIR structure, specialization, project, pipeline and RTL checks passed")
