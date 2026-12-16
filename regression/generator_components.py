#!/usr/bin/env python3
"""Directory, library, and ZIP import with C++, native RTL, and CIRCT models."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import warnings
import zipfile

LITE = os.environ.get("VUL_REGRESSION_LEVEL") == "lite"
ROOT = Path(__file__).resolve().parents[1]
LIBRARY = ROOT / "example-component"
RELAY = LIBRARY / "OffsetRelay"
RELAY_MAIN = ROOT / "example/component_relay/Main.utb"
SIM_MAIN = ROOT / "example/component_sim_only/Main.utb"
EXPECTED_RELAY = "component relay: 15 26 15 26"


def run(*args, error=None):
    result = subprocess.run(args, cwd=ROOT, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=180)
    if error is None:
        assert result.returncode == 0, result.stdout
    else:
        assert result.returncode != 0 and error in result.stdout, result.stdout
    return result.stdout


def generate(tool, main, output, *args, error=None):
    return run(ROOT / "build" / tool, "-m", main, "-o", output, *args, error=error)


def package_zip(destination, directory, extra=None):
    with zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for item in sorted(directory.rglob("*")):
            archive.write(item, item.relative_to(directory))
        if extra:
            with warnings.catch_warnings():
                warnings.filterwarnings("ignore", message="Duplicate name:")
                archive.writestr(*extra)


def test_generation(work, archive):
    sim = work / "sim"
    # Passing the same package twice through different flags is idempotent.
    generate("vulsimgen", RELAY_MAIN, sim, "-c", RELAY, "-C", LIBRARY)
    assert EXPECTED_RELAY in run("bash", sim / "run.sh")
    assert not (sim / "components/SimCounter").exists()
    assert (sim / "sim/top/relay_unit/adder.decl.hpp").is_file()
    assert (sim / "sim/top/relay_unit/adder.impl.hpp").is_file()
    assert not list((sim / "components/OffsetRelay/sim").glob("*.vul"))
    for script in ("build.sh", "release.sh", "debug.sh"):
        assert (sim / script).read_text().count("components/OffsetRelay/sim/relay_math.cpp") == 1
    assert (sim / "components/OffsetRelay/sim/relay_math.hpp").is_file()
    assert (sim / "components/OffsetRelay/sim/relay_math.cpp").is_file()
    decl = (sim / "sim/top/relay_unit/adder.decl.hpp").read_text()
    assert '#include "components/OffsetRelay/sim/relay_math.hpp"' in decl
    run("bash", sim / "build.sh")
    run("bash", sim / "release.sh")

    packed_sim = work / "zip-sim"
    generate("vulsimgen", RELAY_MAIN, packed_sim, "--component", archive)
    assert EXPECTED_RELAY in run("bash", packed_sim / "run.sh")

    rtl = work / "rtl"
    generate("vulrtlgen", RELAY_MAIN, rtl, "-c", RELAY, "-C", LIBRARY)
    assert EXPECTED_RELAY in run("bash", rtl / "run.sh")
    assert not (rtl / "components/SimCounter").exists()
    assert not (rtl / "components/OffsetRelay/sim").exists()

    if os.environ.get("VUL_REGRESSION_CIRCT", "1") == "1" and shutil.which("circt-opt"):
        circt = work / "circt"
        generate("vulrtlgen", RELAY_MAIN, circt, "--circt", "--component", archive)
        assert EXPECTED_RELAY in run("bash", circt / "run.sh")

    release = work / "release"
    log = run(ROOT / "build/vulrtlgen", "-t", RELAY_MAIN.with_name("Top.vul"),
              "--release", "--component", archive, "-o", release)
    assert (release / "components/OffsetRelay/rtl/OffsetRelay.sv").is_file()
    assert (release / "components/OffsetRelay/rtl/offset_relay_math.svh").is_file()
    assert "components/OffsetRelay/rtl/OffsetRelay.sv" in log
    assert not (release / "components.f").exists()
    assert not list(release.rglob("*adder*"))

    sim_only = work / "sim-only"
    generate("vulsimgen", SIM_MAIN, sim_only, "--component", LIBRARY / "SimCounter")
    assert run("bash", sim_only / "run.sh").splitlines()[-4:] == [
        f"component count: {i}" for i in (0, 3, 6, 9)
    ]
    unavailable = work / "rtl-unavailable"
    generate("vulrtlgen", SIM_MAIN, unavailable, "--component-lib", LIBRARY,
             error="Component SimCounter has no RTL implementation at top::counter")
    assert not unavailable.exists()


def test_manifest_precedence(work):
    package = work / "vendor-relay-1.0"
    shutil.copytree(RELAY, package)
    sim_entry = package / "sim/behavior.vul"
    rtl_entry = package / "rtl/entry.sv"
    (package / "sim/OffsetRelay.vul").rename(sim_entry)
    (package / "rtl/OffsetRelay.sv").rename(rtl_entry)
    (package / "sim/OffsetRelay.vul").write_text("discarded_entry;\n")
    rtl_entry.write_text(rtl_entry.read_text().replace(
        "push__vld__ && push__rdy__", "relay_support::active(push__vld__, push__rdy__)"))
    nested = package / "rtl/helpers"
    nested.mkdir()
    (nested / "relay_support.sv").write_text("""`timescale 1ns/1ps
package relay_support;
    function automatic logic active(input logic valid, input logic ready);
        return valid && ready;
    endfunction
endpackage
""")
    manifest = package / "manifest.json"
    settings = json.loads(manifest.read_text())
    settings["simulation"]["source"] = "sim/behavior.vul"
    settings["rtl"]["source"] = "rtl/entry.sv"
    manifest.write_text(json.dumps(settings))

    sim = work / "manifest-sim"
    generate("vulsimgen", RELAY_MAIN, sim, "-c", package)
    assert EXPECTED_RELAY in run("bash", sim / "run.sh")

    renamed_archive = work / "vendor-relay-build.vulcomp"
    package_zip(renamed_archive, package)
    rtl = work / "manifest-rtl"
    generate("vulrtlgen", RELAY_MAIN, rtl, "-c", renamed_archive)
    assert EXPECTED_RELAY in run("bash", rtl / "run.sh")
    assert (rtl / "components/OffsetRelay/rtl/entry.sv").is_file()
    assert (rtl / "components/OffsetRelay/rtl/helpers/relay_support.sv").is_file()
    assert not (rtl / "components/vendor-relay-build").exists()


def test_rejections(work, archive):
    output = work / "rejected"
    generate("vulsimgen", RELAY_MAIN, output, "--component", RELAY, "--component", archive,
             error="Duplicate component module OffsetRelay")

    shadow = work / "shadow-project"
    shutil.copytree(RELAY_MAIN.parent, shadow)
    (shadow / "OffsetRelay.vul").touch()
    generate("vulsimgen", shadow / "Main.utb", output, "--component", RELAY,
             error="conflicts with project module")

    malformed = work / "OffsetRelay"
    shutil.copytree(RELAY, malformed)
    interface = malformed / "interface.vul"
    original = interface.read_text()
    interface.write_text(original + "\nREQUEST_CALLER(relay, push);\n")
    generate("vulsimgen", RELAY_MAIN, output, "-c", malformed, error="REQUEST_CALLER has been retired")
    interface.write_text(original + "\nSERVICE(other) {}\n")
    generate("vulsimgen", RELAY_MAIN, output, "-c", malformed, error="must be a declaration without code block")
    interface.write_text(original)

    model = malformed / "sim/OffsetRelay.vul"
    implementation = model.read_text()
    for content, diagnostic in (
        (implementation.replace("ready=word.value != 0", "handshake=false"), "handshake attribute differs"),
        ("INTERFACE() {}\n" + implementation, "must declare its interface only in interface.vul"),
        (implementation.replace("CHILD_INSTANCE(RelayAdder", "CHILD_INSTANCE(Missing"), "module not found in package: Missing"),
        (implementation.replace("CHILD_INSTANCE(RelayAdder", "CHILD_INSTANCE(OffsetRelay"), "Recursive component simulation instantiation"),
    ):
        model.write_text(content)
        generate("vulsimgen", RELAY_MAIN, output, "-c", malformed, error=diagnostic)
    run(ROOT / "build/vulrtlgen", "-t", malformed / "sim/RelayAdder.vul",
        "-o", output, "-c", malformed, error="Component simulation source cannot be used as the project top")
    independent_rtl = work / "independent-rtl"
    generate("vulrtlgen", RELAY_MAIN, independent_rtl, "-c", malformed, "--release")
    assert (independent_rtl / "components/OffsetRelay/rtl/OffsetRelay.sv").is_file()

    model.write_text("USE_VERSION(selected);\nVERSION(selected) {\n" + implementation + "\n}\n")
    versioned = work / "versioned-component"
    generate("vulsimgen", RELAY_MAIN, versioned, "-c", malformed)
    assert EXPECTED_RELAY in run("bash", versioned / "run.sh")

    adder = malformed / "sim/RelayAdder.vul"
    adder_source = adder.read_text()
    adder.write_text(adder_source.replace("relay_math.hpp", "unlisted.hpp"))
    generate("vulsimgen", RELAY_MAIN, output, "-c", malformed, error="was not found in the simulation source tree")
    adder.write_text(adder_source)

    model.unlink()
    generate("vulsimgen", RELAY_MAIN, output, "-c", malformed, error="Missing component file")
    manifest = malformed / "manifest.json"
    settings = json.loads(manifest.read_text())
    settings["simulation"] = {"kind": "cpp-source"}
    manifest.write_text(json.dumps(settings))
    generate("vulsimgen", RELAY_MAIN, output, "-c", malformed, error="migrate to vul-source")

    for entry, diagnostic in (
        ("manifest.json", "Duplicate component ZIP entry"),
        ("../outside", "Invalid component path"),
    ):
        package_zip(archive, RELAY, (entry, ""))
        generate("vulsimgen", RELAY_MAIN, output, "--component", archive, error=diagnostic)
    assert not (archive.parent.parent / "outside").exists()
    assert not output.exists()

    with tempfile.TemporaryDirectory(prefix="component-output-overlap-", dir=work) as parent:
        package = Path(parent) / "OffsetRelay"
        shutil.copytree(RELAY, package)
        generate("vulsimgen", RELAY_MAIN, parent, "--component", package, "-f",
                 error="Output directory overlaps component package")
        assert (package / "manifest.json").is_file()


def test_header_merge(work):
    package = work / "merge-library/OffsetRelay"
    shutil.copytree(RELAY, package)
    header = package / "header.uh"
    shared = """CONFIG(SharedSize, 2);
ENUM(SharedMode) { Off, On = 4, Next };
ALIAS(SharedWords, OffsetRelayWord, dims=[SharedSize]);
STRUCT(SharedPacket) { SharedWords words; SharedMode mode; };
"""
    header.write_text(header.read_text() + shared)
    project = work / "merge-project"
    shutil.copytree(RELAY_MAIN.parent, project)
    user_header = project / "header.uh"
    original = user_header.read_text()
    duplicate = (RELAY / "header.uh").read_text() + shared.replace(
        "SharedSize, 2", "SharedSize, 1 + 1").replace("Off, On = 4, Next", "Off = 0, On = 4, Next = 5")
    user_header.write_text(original + duplicate)
    output = work / "merge-sim"
    generate("vulsimgen", project / "Main.utb", output, "-c", package)
    assert EXPECTED_RELAY in run("bash", output / "run.sh")
    types = (output / "header.hpp").read_text()
    assert types.count("struct SharedPacket {") == 1

    for before, after, diagnostic in (
        ("1 + 1", "3", "Conflicting global header constant 'SharedSize'"),
        ("Off = 0, On = 4", "On = 4, Off = 0", "Conflicting global header type 'SharedMode'"),
        ("Next = 5", "Next = 6", "Conflicting global header type 'SharedMode'"),
        ("SharedWords words", "SharedWords data", "Conflicting global header type 'SharedPacket'"),
        ("dims=[SharedSize]", "dims=[3]", "Conflicting global header type 'SharedWords'"),
        ("uint32_t value", "uint64_t value", "Conflicting global header type 'OffsetRelayWord'"),
    ):
        user_header.write_text(original + duplicate.replace(before, after))
        generate("vulrtlgen", project / "Main.utb", output, "-c", package, error=diagnostic)

    user_header.write_text(original + "CONFIG(OffsetRelayWord, 1);\n")
    generate("vulsimgen", project / "Main.utb", output, "-c", package,
             error="Conflicting global header symbol 'OffsetRelayWord'")


def test_package_hierarchy(work):
    project = work / "package-hierarchy"
    project.mkdir()
    (project / "Main.utb").write_text("""TOP("Top.vul");
SERVICE(report, ARG(uint32_t) first, ARG(uint32_t) second) { printf("component scope: %u %u\\n", first, second); }
SIMULATION() { sim_nextcycle(); }
""")
    (project / "Top.vul").write_text("""
REQUEST(report, ARG(uint32_t) first, ARG(uint32_t) second);
CHILD_INSTANCE(First, first);
CHILD_INSTANCE(Second, second);
USE_CHILD_QUERY(first, count, first_value, uint32_t);
USE_CHILD_QUERY(second, count, second_value, uint32_t);
TICK_IMPL() { report(first_value(), second_value()); }
""")
    library = project / "packages"
    for name, value in (("First", 11), ("Second", 22)):
        package = library / name
        shutil.copytree(LIBRARY / "SimCounter", package)
        manifest = package / "manifest.json"
        settings = json.loads(manifest.read_text())
        settings["module"] = name
        settings["simulation"]["source"] = f"sim/{name}.vul"
        manifest.write_text(json.dumps(settings))
        (package / "interface.vul").write_text("QUERY(count, uint32_t);\n")
        (package / "sim/SimCounter.vul").unlink()
        (package / f"sim/{name}.vul").write_text("""
CHILD_INSTANCE(Shared, local);
USE_CHILD_QUERY(local, value, local_value, uint32_t);
QUERY(count, uint32_t) { return local_value(); }
""")
        (package / "sim/coeff.hex").write_text(f"{value:x}\n")
        (package / "sim/Shared.vul").write_text(
            f"ROM(coeff, 8, 2, init=coeff.hex);\nQUERY(value, uint32_t) {{ return {value}; }}\n")
    output = work / "package-output"
    generate("vulsimgen", project / "Main.utb", output, "-C", library)
    assert "component scope: 11 22" in run("bash", output / "run.sh")
    assert (output / "components/First/coeff.hex").read_text() == "b\n"
    assert (output / "components/Second/coeff.hex").read_text() == "16\n"

    # A package's cyclic call graph must be diagnosed from ordinary VULC++ calls.
    first = library / "First/sim"
    (first / "First.vul").write_text("""
CHILD_INSTANCE(Shared, left);
CHILD_INSTANCE(Shared, right);
USE_CHILD_SERVICE(left, input, trigger);
CONNECT_CR_CS(left, output, right, input);
CONNECT_CR_CS(right, output, left, input);
TICK_IMPL() { trigger(); }
QUERY(count, uint32_t) { return 0; }
""")
    (first / "Shared.vul").write_text("REQUEST(output);\nSERVICE(input) { output(); }\n")
    generate("vulsimgen", project / "Main.utb", work / "cycle-output", "-C", library,
             error="Cyclic call detected")


def main():
    with tempfile.TemporaryDirectory(prefix="component-regression-") as temporary:
        work = Path(temporary)
        # Keep the archive separate from the directory package with the same module name.
        archive_dir = work / "archives"
        archive_dir.mkdir()
        archive = archive_dir / "OffsetRelay.vulcomp"
        package_zip(archive, RELAY)
        if LITE:
            generate("vulsimgen", RELAY_MAIN, work / "zip-sim", "--component", archive)
            assert EXPECTED_RELAY in run("bash", work / "zip-sim/run.sh")
            generate("vulrtlgen", RELAY_MAIN, work / "zip-rtl", "--component", archive)
            assert (work / "zip-rtl/components.f").is_file()
            test_rejections(work, archive)
            return
        test_generation(work, archive)
        test_rejections(work, archive)
        test_manifest_precedence(work)
        test_package_hierarchy(work)
        test_header_merge(work)


if __name__ == "__main__":
    main()
