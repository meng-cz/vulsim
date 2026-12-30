#!/usr/bin/env python3
"""Exercise the real staging rules with tiny tools and isolated input files."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def check(generator):
    with tempfile.TemporaryDirectory(prefix="vul-assets-") as tmp:
        src = Path(tmp) / "source files"
        out = Path(tmp) / "build files"
        package = out / "install"
        shutil.copytree(ROOT / "cmake", src / "cmake")

        def write(name, text):
            path = src / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
            return path

        write("CMakeLists.txt", """cmake_minimum_required(VERSION 3.20)
project(test_resources C)
add_executable(vulir2static vulir2static.c)
if(NOT VUL_BUILD_PROFILE STREQUAL "STATICIZER")
foreach(tool IN ITEMS vulcpp2ir vulsimgen vulrtlgen vulbuild vulserver vulcomp-core vul-signal-tracer)
    add_executable(${tool} ${tool}.c)
endforeach()
endif()
include(cmake/stage_assets.cmake)
""")
        for tool in ("vulcpp2ir", "vulir2static", "vulsimgen", "vulrtlgen", "vulbuild", "vulserver",
                     "vulcomp-core", "vul-signal-tracer"):
            write(tool + ".c", "int main(void) { return 0; }\n")
        write("tools/vul_pipeline_profile.py", "pass\n")
        write("tools/vulcomp_helper.py", "pass\n")
        script = src / "tools/vulcomp"
        shutil.copy2(ROOT / "tools/vulcomp", script)
        write("config/profile.json", "{}\n")
        write("vullib/runtime/main.cpp", "// runtime\n")
        write("vullib/runtime/test.txt", "ignored\n")
        write("sdk/demo.py", "pass\n")
        write("example/case A/Main.utb", "first\n")
        old = write("example-component/Foo/manifest.json", "{}\n")
        write("doc/userguide/nested/demo.md", "[a](../../../sdk/demo.py) [b](../../component/index.md)")
        write("doc/component/index.md", "[b](../userguide/nested/demo.md)")
        write("example/case A/sub/README.md", "[guide](../../../doc/userguide/nested/demo.md#title)")
        write("example-component/README.md", "[guide](../doc/userguide/nested/demo.md)")
        protocol = ("doc/component/protocol-v1.md", "doc/component/protocol-v1.schema.json",
                    "doc/component/manifest.schema.json")
        history = ("doc/component/refactor-status.md", "doc/component/acceptance.json")
        for name in (*protocol, *history):
            write(name, name)

        def check_docs(root):
            assert (root / "userguide/nested/demo.md").read_text() == (
                "[a](../../sdk/demo.py) [b](../../doc/component/index.md)")
            assert (root / "doc/component/index.md").read_text() == "[b](../../userguide/nested/demo.md)"
            assert (root / "example/case A/sub/README.md").read_text() == (
                "[guide](../../../userguide/nested/demo.md#title)")
            assert (root / "example-component/README.md").read_text() == "[guide](../userguide/nested/demo.md)"
            for name in protocol:
                assert (root / name).read_text() == name
            for name in history:
                assert (src / name).read_text() == name
                assert not os.path.lexists(root / name)

        def configure():
            subprocess.run(["cmake", "-S", src, "-B", out, "-G", generator], check=True)

        def build(*args):
            subprocess.run(["cmake", "--build", out, "--parallel", "1", *args], check=True)

        def check_vulcomp(root):
            launcher = root / "vulcomp"
            assert launcher.read_bytes() == script.read_bytes()
            assert os.access(launcher, os.X_OK)

        configure()
        build("--target", "vulsimgen")
        assert (out / "vullib/runtime/main.cpp").exists()
        assert (out / "config/profile.json").exists()
        check_vulcomp(out)
        assert (out / "vul_pipeline_profile.py").is_file()
        build("--target", "copy_install_dir")
        for root in (out, package):
            check_vulcomp(root)
            assert not (root / "vullib/runtime/test.txt").exists()
            assert (root / "vul_pipeline_profile.py").read_text() == "pass\n"
            for tool in ("vulcpp2ir", "vulir2static", "vulbuild", "vulserver"):
                assert os.access(root / tool, os.X_OK)
            assert os.access(root / "vulsimgen", os.X_OK)
            check_docs(root)
            assert (root / old.relative_to(src)).is_file()
            (root / "example/local.txt").write_text("keep me")
            (root / "vulcomp_local.py").write_text("keep me")
            (root / "doc/component/local.md").write_text("keep me")

        # Simulate the previous FULL target's manifest, including the deleted
        # chapter. Only previously managed files should disappear on upgrade.
        manifest = out / "CMakeFiles/copy_project_dirs.files"
        chapter = "userguide/components/10-refactor-status.md"
        with manifest.open("a") as records:
            for root in (out, package):
                for name in (*history, chapter):
                    path = root / name
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text("obsolete")
                    print(path, file=records)
        configure()
        build()
        for root in (out, package):
            check_docs(root)
            assert not os.path.lexists(root / chapter)
            assert (root / "doc/component/local.md").read_text() == "keep me"

        # A normal regression invocation also runs cmake -S/-B before building.
        def timestamps():
            return {p: p.stat().st_mtime_ns for p in [*package.rglob("*"), out / "vulcomp"] if p.is_file()}

        before = timestamps()
        configure()
        build()
        assert before == timestamps()

        # Retire only the managed helper, leaving local files beside it intact.
        retired = write("tools/vulcomp_retired.py", "pass\n")
        build()
        for root in (out, package):
            assert (root / retired.name).read_bytes() == retired.read_bytes()
        retired.unlink()
        build()
        for root in (out, package):
            assert not os.path.lexists(root / retired.name)
            assert (root / "vulcomp_local.py").read_text() == "keep me"
            check_vulcomp(root)
        assert before == timestamps()

        # Either copy must recover without reconfiguring the project.
        for missing in (out, package):
            (missing / "vulcomp").unlink()
            (missing / "example/case A/sub/README.md").unlink()
            (missing / protocol[0]).unlink()
            build()
            for root in (out, package):
                check_vulcomp(root)
                check_docs(root)
                assert (root / "doc/component/local.md").read_text() == "keep me"

        old.unlink()
        write("example/case A/Main.utb", "changed\n")
        write("vullib/extra/header.hpp", "// added\n")
        write("vulrtlgen.c", "int main(void) { return 1; }\n")
        (out / "vullib/runtime/main.cpp").unlink()
        (package / "sdk/demo.py").unlink()
        build()
        for root in (out, package):
            check_vulcomp(root)
            assert (root / "vullib/runtime/main.cpp").read_text() == "// runtime\n"
            assert (root / "vullib/extra/header.hpp").exists()
            assert (root / "sdk/demo.py").read_text() == "pass\n"
            assert (root / "example/case A/Main.utb").read_text() == "changed\n"
            assert (root / "example/local.txt").read_text() == "keep me"
            assert not (root / old.relative_to(src)).exists()
        assert subprocess.run([package / "vulrtlgen"]).returncode == 1
        for name in ("vulsimgen", "userguide/nested/demo.md", "vulcomp_helper.py"):
            assert before[package / name] == (package / name).stat().st_mtime_ns

        # The standalone tool ships its own inputs without installing any
        # generator executable, project, component tooling or documentation.
        out = Path(tmp) / "standalone"
        subprocess.run(["cmake", "-S", src, "-B", out, "-G", generator,
                        "-DVUL_BUILD_PROFILE=STATICIZER"], check=True)
        build("--target", "vulir2static")
        assert (out / "vullib/runtime/main.cpp").exists()
        assert (out / "config/profile.json").exists()
        assert (out / "sdk/demo.py").exists()
        build("--target", "copy_install_dir")
        package = out / "install"
        assert {item.name for item in package.iterdir()} == {"vulir2static", "vullib", "config", "sdk"}
        assert os.access(package / "vulir2static", os.X_OK)
        (package / "vullib/runtime/main.cpp").unlink()
        (package / "vulir2static").unlink()
        build()
        assert (package / "vullib/runtime/main.cpp").is_file()
        assert os.access(package / "vulir2static", os.X_OK)
        # A minimal source copy for a pure VUL project can omit the SDK.
        (src / "sdk/demo.py").unlink()
        (src / "sdk").rmdir()
        configure()
        build()
        assert not (package / "sdk/demo.py").exists()


check("Unix Makefiles")
if shutil.which("ninja"):
    check("Ninja")
