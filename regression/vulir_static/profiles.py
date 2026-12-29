"""S09: build three external clients in physically separate source trees."""
import argparse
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
TARGETS = {"READER": "vulstatic_reader", "STATIC_SIM": "vulstatic_sim", "STATIC_RTL": "vulstatic_rtl"}


def sources(folder, profile):
    # Exclude the producer files before CMake runs. Missing dependencies must
    # break these builds even when the complete checkout is available nearby.
    vul = folder / "vul"
    vul.mkdir(parents=True)
    shutil.copy(ROOT / "CMakeLists.txt", vul)
    shutil.copytree(ROOT / "third_party", vul / "third_party")
    exclude = {
        "src": {"project.h", "elaboration", "vulcpp", "component", "vcpp.*", "instance_graph.cpp",
                "validate.cpp", "trace.cpp"},
        "src/vulir": {"project.*", "snapshot*", "generation.*", "static_capture.hpp", "capture_checks.hpp",
                      "view.cpp", "bind.cpp", "harness.cpp", "fields.cpp", "headers.cpp", "declaration.cpp"},
        "src/vulir/static": {"capture*", "definitions.cpp", "types.cpp", "logic.cpp", "objects.cpp",
                             "tree.cpp", "inputs.cpp", "trace.cpp", "driver_headers.*", "observation.cpp",
                             "dispatch.cpp"},
        "src/simgen": {"project.cpp"},
        "src/rtlgen": {"project.cpp"},
    }
    if profile != "STATIC_RTL":
        exclude["src"].update({"rtlgen*", "rtlzz_bridge.*", "pipeline_config.*"})
        exclude["src/vulir/static"].add("emit_rtl.cpp")
    else:
        shutil.copytree(ROOT / "rtlzz/src", vul / "rtlzz/src")
        shutil.copy(ROOT / "rtlzz/CMakeLists.txt", vul / "rtlzz")
    if profile != "STATIC_SIM":
        exclude["src"].update({"simgen", "simgen.h"})
        exclude["src/vulir/static"].add("emit_sim.cpp")
    if profile == "READER":
        exclude["src"].update({"emission*", "apiinline", "module", "types"})
        exclude["src/vulir/static"].update({"assemble*", "emit.cpp"})
    else:
        (vul / "tools").mkdir()
        shutil.copy(ROOT / "tools/component_debug.hpp", vul / "tools")

    # Retain only the shared concrete-model and document implementations.
    shared = {
        "src/module": {"instance.cpp", "common.cpp", "signatures.cpp"},
        "src/types": {"layout.cpp"},
        "src/vulir": {"kinds.cpp", "document_schema.cpp", "code_codec.cpp", "document_json.cpp",
                      "draft.cpp", "validate.cpp", "arguments.cpp", "navigation.cpp", "delivery.cpp"},
    }
    if profile == "STATIC_SIM":
        shared["src/apiinline"] = {"utils.cpp"}

    def ignore(path, names):
        directory = Path(path).relative_to(ROOT).as_posix()
        omitted = shutil.ignore_patterns(*exclude.get(directory, ()))(path, names)
        if directory in shared:
            omitted.update(n for n in names if n.endswith(".cpp") and n not in shared[directory])
        return omitted

    shutil.copytree(ROOT / "src", vul / "src", ignore=ignore)
    client = "reader.cpp" if profile == "READER" else "profile_consumer.cpp"
    shutil.copy(Path(__file__).with_name(client), folder / "main.cpp")
    banned = {"vulcore", "vulcpp_frontend", "vuldriver", "vulcpp_to_vulir", "vulir_model",
              "vulstatic", "vulstatic_prepare", "vulstatic_capture", "vulsim_backend", "vulrtl_backend"}
    if profile != "STATIC_RTL":
        banned.update({"vulstatic_rtl", "predicate-expand-objects"})
    if profile != "STATIC_SIM":
        banned.add("vulstatic_sim")
    if profile == "READER":
        banned.update({"vulstatic_assembly", "vul_emission_model", "vulgen_headers"})
    (folder / "CMakeLists.txt").write_text(f"""cmake_minimum_required(VERSION 3.20)
project(OfflineClient LANGUAGES CXX)
add_subdirectory(vul)
foreach(name IN ITEMS {' '.join(sorted(banned))})
    if(TARGET ${{name}})
        message(FATAL_ERROR "Unexpected target ${{name}} in {profile}")
    endif()
endforeach()
add_executable(client main.cpp)
target_compile_definitions(client PRIVATE {profile})
target_link_libraries(client PRIVATE {TARGETS[profile]})
""")


def build(folder, profile, jobs):
    sources(folder, profile)
    binary = folder / "build"
    generator = "Ninja" if shutil.which("ninja") else "Unix Makefiles"
    options = []
    if profile == "READER":
        options = ["-DCMAKE_DISABLE_FIND_PACKAGE_LLVM=ON", "-DCMAKE_DISABLE_FIND_PACKAGE_Clang=ON"]
    print(f"S09 building {profile} with {generator}", flush=True)
    with (folder / "build.log").open("w") as log:
        for command in (["cmake", "-S", folder, "-B", binary, "-G", generator, "-DCMAKE_CXX_FLAGS=-O0",
                         "-DCMAKE_CXX_COMPILER=" + compiler(), "-DVUL_BUILD_PROFILE=" + profile, *options],
                        ["cmake", "--build", binary, "--target", "client", "--parallel", str(jobs)]):
            subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT)
    checks.linkage(binary, "client", profile)
    return binary / "client"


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
