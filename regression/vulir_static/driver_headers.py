"""S05: private C++ driver headers must survive removal of all producer inputs."""
import json
from pathlib import Path
import shutil
import subprocess

from negative import seal
import static_checks as checks
import static_fixtures as fixtures
from tools.design_routes import BACKENDS, BIN, check_reply, compile_replay, environment, exchange, invoke, simulate


HEADERS = {
    "local_test.hpp": """#pragma once
#include "nested_test.hpp"
#include <detail/angle.hpp>
#if 0
# include "absent.hpp"
# include <unused.hpp>
#endif
#if __cplusplus >= 202002L && PRIVATE_FLAG
# define LOCAL_HEADER <macro.hpp>
# include LOCAL_HEADER
#else
# error wrong driver preprocessor context
#endif
#ifdef VM_TRACE
# if VM_TRACE || !defined(VM_SC) || !defined(VM_COVERAGE) || !defined(VM_TRACE_FST) || !defined(VM_TRACE_VCD)
#  error wrong Verilator macro context
# endif
# if __has_include(<verilated.h>) && !defined(VERILATOR_VERILATED_H_)
#  error missing Verilator prelude
# endif
# include <rtl_only.hpp>
#else
# include <sim_only.hpp>
#endif
""",
    "nested_test.hpp": "#define PRIVATE_FLAG 1\n",
    "detail/angle.hpp": '#include "sibling.hpp"\n',
    "detail/sibling.hpp": "#define SIBLING_VALUE 42\n",
    "macro.hpp": "#include <algorithm>\nstatic_assert(SIBLING_VALUE == 42);\n",
    "rtl_only.hpp": "static_assert(VM_TRACE == 0);\n",
    "sim_only.hpp": "static_assert(true);\n",
}


def active(route):
    excluded = "rtl_only.hpp" if route == "sim" else "sim_only.hpp"
    return sorted(HEADERS.keys() - {excluded})


def check_manifest(package):
    doc = checks.manifest(package)
    paths = [checks.ref(doc["files"], key)["path"] for key in doc["inputs"]["driverHeaders"]]
    assert paths == active(doc["target"]["route"]), paths
    assert paths == [entry["path"] for entry in doc["files"] if entry["role"] == "header"]
    headers = doc["driver"]["headers"]
    assert {"kind": "system", "name": "vector"} in headers
    root, = [entry["file"] for entry in headers if entry["kind"] == "file"]
    assert checks.ref(doc["files"], root)["path"] == "local_test.hpp"
    return doc["snapshotId"]


def export_snapshots(work, source, path, outputs):
    requests = [{"op": "load", source: str(path)}]
    for route, result in outputs.items():
        requests.append({"op": "export", "backend": route, "out": str(result / (source + "-snapshot"))})
    for reply in exchange(work, requests):
        check_reply(reply)
    for route, result in outputs.items():
        doc = json.loads((result / (source + "-snapshot") / "manifest.json").read_bytes())
        captured = [name.removeprefix("driver-headers/") for name in doc["inputs"]
                    if name.startswith("driver-headers/")]
        assert sorted(captured) == active(route), captured


def reject(work, args, *diagnostics):
    output = work / "rejected"
    proc = subprocess.run([BIN / "vulbuild", *args, "-o", output], cwd=work, env=environment(work),
                          capture_output=True, text=True)
    assert proc.returncode > 0 and not output.exists(), proc
    assert all(word in proc.stderr for word in diagnostics), proc.stderr


def run(work: Path, lite: bool):
    (work / "tmp").mkdir()
    source = fixtures.setup(work, "prodcon")
    design = source / "design"
    main = design / "Main.utb"
    main.write_text("#include <vector>\n#include <local_test.hpp>\n" + main.read_text())
    for name, content in HEADERS.items():
        path = design / name
        path.parent.mkdir(exist_ok=True)
        path.write_text(content)
    (design / "unused.hpp").write_text("#error inactive include\n")
    draft = design / "project.json"
    invoke(work, BIN / "vulcpp2ir", "-m", main, "-o", draft)
    outputs = {}
    for route in BACKENDS:
        result = fixtures.produce(source, route)
        snapshot_id = check_manifest(result / "snapshot")
        direct, saved = result / "draft", result / "draft-snapshot"
        args = [BIN / "vulbuild", "--ir", draft, "--backend", route]
        invoke(work, *args, "-o", direct)
        invoke(work, *args, "--emit-static", "-o", saved)
        assert check_manifest(saved) == snapshot_id
        checks.compare(result / "reference", direct, route)
        outputs[route] = result
    export_snapshots(work, "main", main, outputs)
    export_snapshots(work, "ir", draft, outputs)

    # The reader validates the ordered closure without re-running the preprocessor.
    broken = shutil.copytree(outputs["sim"] / "snapshot", work / "broken")
    doc = checks.manifest(broken)
    original = doc["inputs"]["driverHeaders"]
    for entries in (original[1:], original[::-1], original + original[:1], doc["inputs"]["runtime"][:1]):
        doc["inputs"]["driverHeaders"] = entries
        (broken / "static.json").write_bytes(seal(doc))
        reject(work, ["--static", broken], "IR_")
    doc["inputs"]["driverHeaders"] = original
    headers = doc["driver"]["headers"]
    root_index, = [i for i, header in enumerate(headers) if header["kind"] == "file"]
    for name, code in (("local_test.hpp", "IR_BIND"), ("../outside.hpp", "IR_JSON")):
        headers[root_index] = {"kind": "system", "name": name}
        (broken / "static.json").write_bytes(seal(doc))
        result = subprocess.run([BIN / "vulstatic_read", broken], cwd=work, env=environment(work),
                                capture_output=True, text=True)
        assert result.returncode == 1 and f"{code} at /driver/headers/{root_index}/name:" in result.stderr, result

    # Exercise missing inputs on both live paths before moving the inputs.
    nested = design / "detail/sibling.hpp"
    nested.unlink()
    fixtures.expect_failure(source, "sim", "sibling.hpp")
    sim = ["--ir", draft, "--backend", "sim"]
    for flags in ([], ["--emit-static"]):
        reject(work, sim + flags, "IR_NOT_FOUND", "local_test.hpp", "angle.hpp", "sibling.hpp")
    outside = source / "outside.hpp"
    outside.write_text(HEADERS["detail/sibling.hpp"])
    nested.symlink_to(outside)
    reject(work, sim + ["--emit-static"], "Symbolic link", "sibling.hpp")
    nested.unlink()
    nested.write_text('#include "../../outside.hpp"\n')
    reject(work, sim + ["--emit-static"], "outside declared roots", "outside.hpp")
    nested.write_text(HEADERS["detail/sibling.hpp"])
    rtl_only = design / "rtl_only.hpp"
    rtl_only.unlink()
    for route in BACKENDS:
        if route != "sim":
            fixtures.expect_failure(source, route, "rtl_only.hpp")
            reject(work, ["--ir", draft, "--backend", route, "--emit-static"],
                   "IR_NOT_FOUND", "local_test.hpp", "rtl_only.hpp")
    rtl_only.write_text(HEADERS["rtl_only.hpp"])

    # Draft detached from its roots. Rebind a renamed file and a second
    # dependency. The other headers are found relative to the bound file.
    detached = work / "detached"
    detached.mkdir()
    draft = draft.rename(detached / "project.json")
    sim = ["--ir", draft, "--backend", "sim"]
    reject(work, sim + ["--emit-static"], "IR_NOT_FOUND", "local_test.hpp")
    bound = design.rename(source / "with spaces")
    root = (bound / "local_test.hpp").rename(bound / "physical.hpp")
    macro = (bound / "macro.hpp").rename(source / "renamed.hpp")
    bindings = ["--header", f"local_test.hpp={root}", "--header", f"macro.hpp={macro}"]
    reject(work, sim + bindings + bindings, "Duplicate header")
    reject(work, sim + bindings + ["--header", f"fixint.hpp={macro}"], "Conflicting driver header")
    reject(work, sim + ["--header", f"../escape.hpp={root}"], "Invalid header path")
    reject(work, sim + ["--header", f"local_test.hpp={source / 'missing'}"], "Missing driver header")
    reject(work, sim + bindings + ["--header", f"unused.hpp={macro}"], "Unused driver header")
    reject(work, ["--static", outputs["sim"] / "snapshot", *bindings], "only accepts")
    reject(work, ["--snapshot", outputs["sim"] / "snapshot", *bindings], "only accepts")
    for route, result in outputs.items():
        args = [BIN / "vulbuild", "--ir", draft, "--backend", route, *bindings]
        invoke(work, *args, "-o", result / "bound")
        invoke(work, *args, "--emit-static", "-o", result / "bound-snapshot")
        assert check_manifest(result / "bound-snapshot") == check_manifest(result / "snapshot")
        checks.compare(result / "reference", result / "bound", route)

    shutil.rmtree(source)
    shutil.rmtree(detached)
    expected = "".join(f"{2*i}: Output: {i*(i-1)}\n" for i in range(10)).encode()
    for route, result in outputs.items():
        fixtures.consume(result, route)
        for name in ("main", "ir"):
            replay = result / (name + "-replay")
            checks.isolated(BIN / "vulbuild", work, "--snapshot", result / (name + "-snapshot"), "-o", replay)
            checks.compare(result / "reference", replay, route)
        for name in ("draft", "bound"):
            offline = result / (name + "-out")
            checks.isolated(BIN / "vulbuild", work, "--static", result / (name + "-snapshot"), "-o", offline)
            checks.compare(result / "reference", offline, route)
        # The lite matrix compiles the byte-compared offline output once.
        for name in (("bound-out",) if lite else ("reference", "draft", "bound-out")):
            out = result / name
            for path in active(route):
                assert (out / path).read_text() == HEADERS[path]
            assert not (out / "unused.hpp").exists()
            assert simulate(compile_replay(out, route), out, {}) == expected
            print(f"S05 private driver headers {route} {name} PASS", flush=True)
