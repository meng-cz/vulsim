"""S05: private C++ driver headers must survive removal of all producer inputs."""
import json
import os
from pathlib import Path
import shutil
import subprocess

from negative import contents, seal
from publication import CAPTURE, probe
import archive_changes
import static_checks as checks
import static_fixtures as fixtures
from tools.design_routes import (BACKENDS, BIN, check_reply, compile_replay, environment, exchange,
                                 invoke, replay_command, simulate)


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
#if __has_include("header.hpp")
#include "only_after_emit.hpp"
#endif
#if __has_include("sim/top.decl.hpp") && __has_include(<sim/top.impl.hpp>)
# include "after_decl.hpp"
#endif
#if __has_include("VTopModule_sim_top.h")
#include "only_after_verilate.hpp"
#endif
#ifdef VERILATED_VTOPMODULE_SIM_TOP_H_
# include "after_guard.hpp"
#endif
#if __has_include(<optional.hpp>) && defined(ONLY_AT_COMPILE_TIME)
# include <optional.hpp>
#endif
#if defined(__OPTIMIZE__) && (!defined(VM_TRACE) || defined(__OPTIMIZE_SIZE__))
# include <optimized.hpp>
#endif
""",
    "nested_test.hpp": "#define PRIVATE_FLAG 1\n",
    "detail/angle.hpp": '#include "sibling.hpp"\n',
    "detail/sibling.hpp": "#define SIBLING_VALUE 42\n",
    "macro.hpp": "#include <algorithm>\nstatic_assert(SIBLING_VALUE == 42);\n",
    "rtl_only.hpp": "static_assert(VM_TRACE == 0);\n",
    "sim_only.hpp": "static_assert(true);\n",
    "only_after_emit.hpp": "static_assert(true);\n",
    "after_decl.hpp": """#if !__has_include("sim.decl.hpp") || !__has_include("VulTestMain.hpp")
# error missing simulation driver
#endif
""",
    "only_after_verilate.hpp": "static_assert(true);\n",
    "after_guard.hpp": """#if !__has_include("obj_dir/VTopModule_sim_top.h")
# error missing Verilator output
#endif
""",
    "optional.hpp": "static_assert(true);\n",
    "optimized.hpp": "static_assert(true);\n",
}


def active(route):
    sim = {"sim_only.hpp", "only_after_emit.hpp", "after_decl.hpp"}
    rtl = {"rtl_only.hpp", "only_after_verilate.hpp", "after_guard.hpp"}
    return sorted(HEADERS.keys() - (rtl if route == "sim" else sim))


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


def reject(work, args, *diagnostics, tool="vulbuild"):
    output = work / "rejected"
    proc = subprocess.run([BIN / tool, *args, "-o", output], cwd=work, env=environment(work),
                          capture_output=True, text=True)
    assert proc.returncode > 0 and not output.exists(), proc
    assert all(word in proc.stderr for word in diagnostics), proc.stderr


def default_build(out, route):
    env = dict(environment(out), MAKEFLAGS="-j1")
    env.pop("VULCOMP_DRIVER_MODE")
    command = ["bash", "build.sh"] if route == "sim" else [out / "run.sh"]
    return command, env


def default_run(out, route):
    # compile_replay overrides optimization. Also exercise the actual build
    # defaults that define the driver preprocessing environment.
    (out / "tmp").mkdir()
    command, env = default_build(out, route)
    proc = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=180)
    assert proc.returncode == 0, (proc.stdout[-2000:], proc.stderr[-2000:])
    return simulate(out / "Main", out, {}) if route == "sim" else (out / "simulation.log").read_bytes()


def build_inputs(out, route, default):
    command, env = default_build(out, route) if default else (replay_command(out, route), environment(out))
    # Only the per-output working directory, HOME and scratch path relocate.
    for key, path in (("HOME", out), ("TMPDIR", out / "tmp")):
        if env[key] == str(path):
            del env[key]
    args = [p.relative_to(out) if isinstance(p, Path) and p.is_relative_to(out) else p for p in command]
    files = {}
    for path in (out, *out.rglob("*")):
        if path.is_symlink() or not (path.is_file() or path.is_dir()):
            return None
        # checks.compare already checked the source maps. Only the quick
        # reference/Draft pair has different source spans. Neither the
        # main.cpp command nor the Verilator driver uses these sidecars.
        data = None
        if path.is_file() and (default or path.suffix not in (".dbgmap", ".signals")):
            data = path.read_bytes()
            if os.fsencode(out) in data:
                return None
        files[path.relative_to(out)] = (path.stat().st_mode, data)
    return args, env, files


def check_builds(result, route, lite, expected):
    groups = [(True, ("bound-out",))] if lite else [
        (False, ("reference", "draft")), (True, ("bound-out", "candidate-out"))]
    for default, names in groups:
        for name in names:
            out = result / name
            for path in active(route):
                assert (out / path).read_text() == HEADERS[path]
            assert not (out / "unused.hpp").exists()
        # Compare pristine trees before either build creates extra files.
        builds = names
        if len(names) == 2:
            first, second = names
            inputs = build_inputs(result / first, route, default)
            if inputs is not None and inputs == build_inputs(result / second, route, default):
                builds = (first,)
        for name in builds:
            out = result / name
            actual = default_run(out, route) if default else simulate(compile_replay(out, route), out, {})
            assert actual == expected, actual
            print(f"S05 private driver headers {route} {name} PASS", flush=True)
        if builds != names:
            print(f"S05 private driver headers {route} {names[1]} PASS (same build inputs as {names[0]})", flush=True)


def mixed_parents(work):
    # The same leaf definition is shared by two distinct parent variants.
    source = work / "mixed"
    source.mkdir()
    (source / "Main.utb").write_text(
        '#include <leaf_test.hpp>\nTOP("Top.vul");\nQUERY(result, uint32_t);\n'
        'SIMULATION() { sim_reset(); assert(result() == 99); }\n')
    (source / "Top.vul").write_text(
        "CHILD_INSTANCE(PE, a, dims=[2], PARAM(ROW)=COORD(0));\n"
        "USE_CHILD_QUERY(a[1], result, child, uint32_t);\nQUERY(result, uint32_t) { return child(); }\n")
    (source / "PE.vul").write_text(
        "INTERFACE() { PARAMETER(ROW, 0); QUERY(result, uint32_t); }\n"
        "CHILD_INSTANCE(Leaf, leaf);\nUSE_CHILD_QUERY(leaf, result, child, uint32_t);\n"
        "QUERY(result, uint32_t) { return child(); }\n")
    (source / "Leaf.vul").write_text("QUERY(result, uint32_t) { return 99; }\n")
    (source / "leaf_test.hpp").write_text(
        '#if defined(__cpp_lib_variant) && __has_include("sim/top/a/leaf.decl.hpp")\n'
        '# include "mixed_parent.hpp"\n#else\n# error missing shared leaf declaration\n#endif\n')
    (source / "mixed_parent.hpp").write_text("static_assert(true);\n")
    draft = source / "mixed.json"
    invoke(work, BIN / "vulcpp2ir", "-m", source / "Main.utb", "-o", draft)
    package, snapshot = work / "mixed-static", work / "mixed-snapshot"
    invoke(work, BIN / "vulir2static", "--ir", draft, "--backend", "sim", "-o", package)
    for reply in exchange(work, [{"op": "load", "ir": str(draft)},
                                 {"op": "export", "backend": "sim", "out": str(snapshot)}]):
        check_reply(reply)
    shutil.rmtree(source)
    generated, replay = work / "mixed-out", work / "mixed-replay"
    checks.isolated(BIN / "vulbuild", work, "--static", package, "-o", generated)
    checks.isolated(BIN / "vulbuild", work, "--snapshot", snapshot, "-o", replay)
    checks.compare(generated, replay, "sim")
    assert "#include <variant>" in (generated / "sim/top/a/leaf.decl.hpp").read_text()
    assert (generated / "mixed_parent.hpp").is_file()
    assert simulate(compile_replay(generated, "sim"), generated, {}) == b""
    print("S05 private driver headers sim mixed parent variants PASS", flush=True)


def run(work: Path, lite: bool):
    archive_changes.run(work / "archive-changes")
    (work / "tmp").mkdir()
    mixed_parents(work)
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
    changing = design / "changing.hpp"
    changing.write_text(HEADERS["local_test.hpp"])
    probe(work, "stale-header", "sim", draft, work / "stale", CAPTURE, "IR_STALE", (changing,))
    assert changing.read_text().endswith("// concurrent edit\n") and not (work / "stale").exists()
    outputs = {}
    for route in BACKENDS:
        result = fixtures.produce(source, route)
        snapshot_id = check_manifest(result / "snapshot")
        direct, saved = result / "draft", result / "draft-snapshot"
        args = [BIN / "vulbuild", "--ir", draft, "--backend", route]
        invoke(work, *args, "-o", direct)
        invoke(work, *args, "--emit-static", "-o", saved)
        assert check_manifest(saved) == snapshot_id
        candidate = result / "draft-candidate"
        invoke(work, BIN / "vulir2static", *args[1:], "-o", candidate)
        assert contents(candidate) == contents(saved)
        # A quoted include first finds the original sibling of local_test.hpp.
        # Binding just that sibling to the same file must be idempotent.
        nested = "only_after_emit.hpp" if route == "sim" else "only_after_verilate.hpp"
        binding = ["--header", f"{nested}={design / nested}"]
        for tool, flags in (("vulir2static", []), ("vulbuild", ["--emit-static"])):
            rebound = result / ("sibling-" + tool)
            invoke(work, BIN / tool, *args[1:], *binding, *flags, "-o", rebound)
            assert contents(rebound) == contents(saved)
        reject(work, [*args[1:], "--header", f"{nested}={design / 'macro.hpp'}"],
               "Conflicting driver header", nested)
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
    for route in BACKENDS:
        name = "only_after_emit.hpp" if route == "sim" else "only_after_verilate.hpp"
        (design / name).unlink()
        args = ["--ir", draft, "--backend", route]
        for tool, flags in (("vulbuild", ["--emit-static"]), ("vulir2static", [])):
            reject(work, args + flags, "IR_NOT_FOUND", "local_test.hpp", name, tool=tool)
        (design / name).write_text(HEADERS[name])
        conflicts = (("header.hpp", "sim/top.decl.hpp") if route == "sim" else
                     ("obj_dir/VTopModule_sim_top.h", "VTopModule_sim_top.h"))
        for conflict in conflicts:
            reject(work, args + ["--header", f"{conflict}={design / name}"], "Conflicting driver header", conflict)
    assert not (design / "header.hpp").exists() and not (design / "obj_dir").exists()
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
    reject(work, sim + bindings + ["--header", f"unused.hpp={macro}"],
           "Unused driver header", "__has_include(<unused.hpp>)")
    reject(work, ["--static", outputs["sim"] / "snapshot", *bindings], "only accepts")
    reject(work, ["--snapshot", outputs["sim"] / "snapshot", *bindings], "only accepts")
    renamed = {name: (bound / name).rename(source / ("physical-" + name))
               for name in ("only_after_emit.hpp", "only_after_verilate.hpp", "optional.hpp")}
    for route, result in outputs.items():
        args = [BIN / "vulbuild", "--ir", draft, "--backend", route, *bindings]
        for name, file in renamed.items():
            if name in active(route):
                args.extend(["--header", f"{name}={file}"])
        invoke(work, *args, "-o", result / "bound")
        invoke(work, *args, "--emit-static", "-o", result / "bound-snapshot")
        candidate = result / "bound-candidate"
        invoke(work, BIN / "vulir2static", *args[1:], "-o", candidate)
        assert contents(candidate) == contents(result / "bound-snapshot")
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
        candidate = result / "candidate-out"
        checks.isolated(BIN / "vulbuild", work, "--static", result / "draft-candidate", "-o", candidate)
        checks.compare(result / "reference", candidate, route)
        check_builds(result, route, lite, expected)
