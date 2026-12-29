"""Build external clients from separate source allowlists (S09 and DEV-016)."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools import design_routes as routes
from tools.cxx import compiler
import static_checks as checks

ROOT = routes.ROOT
HERE = Path(__file__).resolve().parent
TARGETS = {"READER": "vulstatic_reader", "STATIC_SIM": "vulstatic_sim", "STATIC_RTL": "vulstatic_rtl"}

# These groups describe the files an independent developer can actually have.
# Never derive them from the CMake targets or compiler dependency output.
DOCUMENT = """
CMakeLists.txt third_party/json/json.hpp
src/cppparse/source.* src/errormsg.* src/stringop.hpp src/type.*
src/vulir/arguments.* src/vulir/code_codec.* src/vulir/diagnostic.* src/vulir/identifiers.cpp src/vulir/validation_error.hpp
src/vulir/document_* src/vulir/draft.* src/vulir/kinds.* src/vulir/location_error.hpp
src/vulir/model.hpp src/vulir/navigation.* src/vulir/source_ref.hpp src/vulir/validate.*
"""
FRONTEND = """
tools/vulcpp2ir.cpp src/cppparse.hpp src/cppparse/macro_entries.cpp src/cppparse/scanning.cpp
src/toposort.hpp src/vullib.hpp src/vulir/input.hpp src/vulir/unit_binding.hpp
src/vulcpp/CMakeLists.txt src/vulcpp/common.* src/vulcpp/convert.* src/vulcpp/declaration_args.*
src/vulcpp/discovery.* src/vulcpp/ir_fields.* src/vulcpp/module_parser.* src/vulcpp/pipeline_reader.*
src/vulcpp/reader.* src/vulcpp/source_files.hpp src/vulcpp/test_parser.*
"""
FORMAT = """
src/vullib.hpp src/vulir/static/reader.cmake src/vulir/static/codec.* src/vulir/static/files.cpp
src/vulir/static/names.hpp src/vulir/static/markers.hpp src/vulir/static/model.hpp src/vulir/static/pins.hpp
src/vulir/static/ports.hpp src/vulir/static/records.hpp src/vulir/static/runtime.hpp
src/vulir/static/topology.cpp src/vulir/static/tree.hpp src/vulir/static/validation*
"""
READER = """
src/vulir/static/internal.hpp src/vulir/static/reader.hpp src/vulir/static/storage.* src/vulir/target.hpp
"""
MODEL = """
src/vulir/artifacts.hpp src/vulir/commands.hpp src/vulir/edit_plan.* src/vulir/editor_internal.hpp
src/vulir/hardware.cpp src/vulir/input.hpp src/vulir/load_units.* src/vulir/operations.*
src/vulir/patch.cpp src/vulir/queries.cpp src/vulir/references.cpp src/vulir/schema.*
src/vulir/target.hpp src/vulir/tree.cpp
"""
CONCRETE = """
src/apiinline/utils.* src/bundle_cpp.* src/bundlelib.* src/concrete_children.cpp src/configexpr.*
src/configlib.* src/driver_contract.hpp src/driver_validation.cpp src/emission_project.hpp src/instance_graph.h
src/module/common.* src/module/connections.hpp src/module/definition.hpp src/module/harness.hpp
src/module/instance.* src/module/resources.hpp src/module/schedule.hpp src/module/signatures.cpp
src/module/staged.hpp src/module/transactions.hpp src/port_shape.* src/rtl_ports.*
src/types/argument_expressions.hpp src/types/array_aliases.hpp src/types/binding*.hpp src/types/layout.*
src/vulir/emit_options.hpp src/cxx_compiler.hpp src/debugmap.hpp src/resource_utils.hpp src/toposort.hpp
"""
CORE = """
doc/component/manifest.schema.json third_party/miniz/miniz.* src/component/* src/elaboration/*
src/instance_graph.cpp src/module/*.cpp src/module/*.hpp src/project.h src/types/bundle_declarations.cpp
src/types/canonicalize_ports.cpp src/types/specialize.* src/validate.*
src/vulir/archive.hpp src/vulir/assess.* src/vulir/assess_sim.cpp src/vulir/assess_rtl.cpp src/vulir/bind.* src/vulir/capture_checks.hpp
src/vulir/declaration.* src/vulir/fields.cpp src/vulir/frozen.hpp src/vulir/harness.cpp
src/vulir/headers.cpp src/vulir/project.* src/vulir/snapshot.* src/vulir/view.cpp
src/vulir/static/capture_bridge.hpp src/vulir/static/capture_definitions.hpp
src/vulir/static/concrete.hpp src/vulir/static/definitions.cpp src/vulir/static/driver_headers.*
src/vulir/static/logic.cpp src/vulir/static/objects.cpp src/vulir/static/tree.cpp src/vulir/static/types.cpp
"""
INPUTS = """
src/breakpoint.hpp src/trace.hpp src/vulir/compilation_inputs.hpp src/vulir/static/inputs.hpp
"""
STATICIZER = """
src/trace.cpp src/vulir/static/capture_inputs.hpp src/vulir/static/capture_records.cpp
src/vulir/static/inputs.cpp src/vulir/static/observation.cpp src/vulir/static/trace.cpp
src/vulir/staticizer.hpp src/vulir/staticizer/* src/vulir/unit_binding.hpp
tools/draft_host.* tools/vulir2static.cpp cmake/stage_assets.cmake cmake/copy_vullib.cmake
config/* vullib/**/* sdk/**/*.py
"""
ASSEMBLY = """
src/emission/* src/emission_groups.cpp src/module/stage_sites.hpp src/transaction_journal.hpp
src/vulir/artifacts.hpp src/vulir/delivery.cpp src/vulir/emission.hpp src/vulir/emission_inputs.hpp
src/vulir/static.hpp src/vulir/static/CMakeLists.txt src/vulir/static/assemble_*.cpp
src/vulir/static/bridge.hpp src/vulir/static/concrete.hpp src/vulir/static/definitions.hpp
src/vulir/static/emission.hpp src/vulir/static/emit.cpp tools/component_debug.hpp
"""
SIM = "src/simgen.h src/simgen/* src/vulir/static/emit_sim.cpp"
RTL = """
rtlzz/CMakeLists.txt rtlzz/src/**/* src/apiinline/* src/pipeline_config.* src/rtlgen.h
src/rtlgen/* src/rtlgen_rtlzz.cpp src/rtlzz_bridge.* src/vulir/static/emit_rtl.cpp
"""
GROUPS = {
    "FRONTEND": FRONTEND,
    "MODEL": FORMAT + MODEL,
    "CORE": FORMAT + MODEL + CONCRETE + CORE,
    "STATICIZER": FORMAT + MODEL + CONCRETE + CORE + READER + INPUTS + STATICIZER,
    "READER": FORMAT + READER,
    "STATIC_SIM": FORMAT + READER + CONCRETE + INPUTS + ASSEMBLY + SIM,
    "STATIC_RTL": FORMAT + READER + CONCRETE + INPUTS + ASSEMBLY + RTL,
}


def checkout(vul, profile):
    files = set()
    for pattern in (DOCUMENT + GROUPS[profile]).split():
        matched = {p.relative_to(ROOT) for p in ROOT.glob(pattern) if p.is_file()}
        assert matched, pattern
        files.update(matched)
    files.difference_update({Path("src/simgen/project.cpp"), Path("src/rtlgen/project.cpp")})
    for file in sorted(files):
        (vul / file.parent).mkdir(parents=True, exist_ok=True)
        shutil.copy(ROOT / file, vul / file)
    return sorted(file.as_posix() for file in files)


def sources(folder, profile):
    files = checkout(folder / "vul", profile)
    (folder / "sources.txt").write_text("\n".join(files) + "\n")
    shutil.copy(HERE / "CMakeLists.txt", folder)
    allowed = {folder.resolve() / "vul" / name for name in files}
    if profile != "FRONTEND":
        client = {"READER": "reader.cpp", "MODEL": "../vulcore_consumer/model.cpp",
                  "CORE": "assess.cpp", "STATICIZER": "capture.cpp"}.get(profile, "profile_consumer.cpp")
        shutil.copy(HERE / client, folder / "main.cpp")
        allowed.add(folder.resolve() / "main.cpp")
    if profile in ("CORE", "STATICIZER"):
        for name in ("assess.cpp", "assess_main.cpp"):
            shutil.copy(HERE / name, folder)
            allowed.add(folder.resolve() / name)
    return allowed


def build(folder, profile, jobs):
    allowed = sources(folder, profile)
    binary = folder / "build"
    generator = "Ninja" if shutil.which("ninja") else "Unix Makefiles"
    options = []
    if profile in ("STATIC_SIM", "STATIC_RTL"):
        options.append("-DCMAKE_DISABLE_FIND_PACKAGE_LibXml2=ON")
    if profile in ("READER", "FRONTEND", "MODEL"):
        options = ["-DCMAKE_DISABLE_FIND_PACKAGE_LLVM=ON", "-DCMAKE_DISABLE_FIND_PACKAGE_Clang=ON"]
    if profile in ("FRONTEND", "MODEL"):
        options.append("-DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON")
    print(f"Building {profile} with {generator}: {folder}", flush=True)
    with (folder / "build.log").open("w") as log:
        for command in (["cmake", "-S", folder, "-B", binary, "-G", generator, "-DCMAKE_CXX_FLAGS=-O0",
                         "-DCMAKE_CXX_COMPILER=" + compiler(), "-DVUL_BUILD_PROFILE=" + profile, *options],
                        ["cmake", "--build", binary, "--parallel", str(jobs)]):
            print(*command, file=log, flush=True)
            subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT)
    entries = json.loads((binary / "compile_commands.json").read_text())
    for entry in entries:
        source = Path(entry["file"]).resolve()
        assert source in allowed, source
        if source.suffix == ".cpp":
            assert "-O0" in entry["command"].split(), entry
    if profile in ("CORE", "STATICIZER"):
        for scope in ("PRIVATE", "PUBLIC"):
            output = checks.isolated(binary / ("wrapped_" + scope), folder)
            assert output.strip() == "Editable Valid IR_UNSUPPORTED", output
            (folder / f"wrapped_{scope}.log").write_text(output)
            print(f"A03 {profile} {scope} static adapter PASS", flush=True)
    if profile == "STATICIZER":
        checks.linkage(binary, "vul/vulir2static", profile, folder)
    client = "vul/vulcpp2ir" if profile == "FRONTEND" else "client"
    checks.linkage(binary, client, profile, folder)
    return binary / client


def generate(work):
    # Keep the producer separate. Drop the project and Draft before testing
    # any client and retain only the reference files and sealed snapshots.
    with tempfile.TemporaryDirectory(dir=work) as temp:
        live = Path(temp)
        routes.prepare(live, routes.PRODCON, False)
        draft = live / "project.json"
        routes.convert(live, routes.PRODCON, draft)
        for route in routes.BACKENDS:
            target = work / route
            target.mkdir()
            command = [routes.BIN / "vulbuild", "--ir", draft, "--backend", route]
            routes.invoke(live, *command, "-o", target / "out")
            routes.invoke(live, *command, "--emit-static", "-o", target / "snap")


def exercise(work, fixtures, clients):
    for route in routes.BACKENDS:
        case = work / ("test-" + route)
        case.mkdir()
        source = fixtures[route] / "snap"
        saved = case / "saved"
        doc = checks.manifest(source)
        checks.check(routes.PRODCON, doc, route)
        report = checks.isolated(clients["READER"], case, source, saved)
        assert report.split()[0] == doc["snapshotId"], report
        assert (saved / "static.json").read_bytes() == (source / "static.json").read_bytes()
        selected = "STATIC_SIM" if route == "sim" else "STATIC_RTL"
        rejected = "STATIC_RTL" if route == "sim" else "STATIC_SIM"
        output = case / "out"
        report = checks.isolated(clients[selected], case, saved, output)
        assert report.strip() == doc["snapshotId"], report
        checks.compare(fixtures[route] / "out", output, route)
        error = checks.isolated(clients[rejected], case, saved, case / "bad", reject=True)
        assert "IR_BIND at /target/route:" in error and not (case / "bad").exists(), error
        print(f"S09 {route} PASS: reader round-trip, {selected} artifacts, {rejected} rejection", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=os.getenv("VUL_REGRESSION_JOBS", "4"))
    parser.add_argument("--work", type=Path, default=routes.BIN / "regression/static-profiles")
    parser.add_argument("--fixtures", type=Path, help="reuse isolated prodcon snap/out directories")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("expected positive --jobs")
    args.work.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="run-", dir=args.work.resolve()))
    print(f"S09 logs and artifacts: {work}", flush=True)
    if args.fixtures:
        fixtures = {route: args.fixtures.resolve() / ("example__prodcon__Main.utb-" + route)
                    for route in routes.BACKENDS}
    else:
        generate(work)
        fixtures = {route: work / route for route in routes.BACKENDS}
    clients = {profile: build(work / profile, profile, args.jobs) for profile in TARGETS}
    exercise(work, fixtures, clients)


if __name__ == "__main__":
    main()
