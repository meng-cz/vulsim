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
        write("tools/vulcomp", '#!/bin/sh\necho "$@"\n').chmod(0o755)
        creator = "vul-comp-creater"
        script = src / "tools" / creator
        shutil.copy2(ROOT / "tools" / creator, script)
        os.utime(script, (1, 1))  # Also ensure ordering on coarse timestamp filesystems.
        write("tools/vul_pipeline_profile.py", "pass\n")
        write("tools/vulcomp_helper.py", "pass\n")
        write("config/profile.json", "{}\n")
        write("vullib/runtime/main.cpp", "// runtime\n")
        write("vullib/runtime/test.txt", "ignored\n")
        write("sdk/demo.py", "pass\n")
        write("example/case A/Main.utb", "first\n")
        old = write("example-component/Foo/manifest.json", "{}\n")
        write("doc/userguide/nested/demo.md", "[a](../../../sdk/demo.py) [b](../../component/index.md)")
        write("doc/component/index.md", "[b](../userguide/nested/demo.md)")

        def configure():
            subprocess.run(["cmake", "-S", src, "-B", out, "-G", generator], check=True)

        def build(*args):
            subprocess.run(["cmake", "--build", out, "--parallel", "1", *args], check=True)

        def check_launcher(root):
            launcher = root / creator
            assert launcher.read_bytes() == script.read_bytes() and os.access(launcher, os.X_OK)
            result = subprocess.run([launcher], cwd=src, capture_output=True, text=True, check=True)
            assert result.stdout.strip() == "new --interactive"
            assert "vulcomp new --interactive" in result.stderr

        configure()
        build("--target", "vulsimgen")
        assert (out / "vullib/runtime/main.cpp").exists()
        assert (out / "config/profile.json").exists()
        assert os.access(out / "vulcomp", os.X_OK)
        assert (out / "vul_pipeline_profile.py").is_file()
        build("--target", "copy_install_dir")
        for root in (out, package):
            check_launcher(root)
            assert not (root / "vullib/runtime/test.txt").exists()
            assert (root / "vul_pipeline_profile.py").read_text() == "pass\n"
            for tool in ("vulcpp2ir", "vulir2static", "vulbuild", "vulserver"):
                assert os.access(root / tool, os.X_OK)
            assert os.access(root / "vulcomp", os.X_OK) and os.access(root / "vulsimgen", os.X_OK)
            assert (root / "userguide/nested/demo.md").read_text() == (
                "[a](../../sdk/demo.py) [b](../../doc/component/index.md)")
            assert (root / "doc/component/index.md").read_text() == "[b](../../userguide/nested/demo.md)"
            assert (root / old.relative_to(src)).is_file()
            (root / "example/local.txt").write_text("keep me")

        # Reconfigure a tree that previously built the legacy binary. Both
        # old copies are newer than the script, so timestamps alone won't do.
        for root in (out, package):
            shutil.copyfile(root / "vulsimgen", root / creator)
            assert (root / creator).stat().st_mtime_ns > script.stat().st_mtime_ns
        configure()
        build()
        for root in (out, package):
            check_launcher(root)

        # A normal regression invocation also runs cmake -S/-B before building.
        def timestamps():
            return {p: p.stat().st_mtime_ns for p in [*package.rglob("*"), out / creator] if p.is_file()}

        before = timestamps()
        configure()
        build()
        assert before == timestamps()
        old.unlink()
        write("example/case A/Main.utb", "changed\n")
        write("vullib/extra/header.hpp", "// added\n")
        write("vulrtlgen.c", "int main(void) { return 1; }\n")
        (out / "vullib/runtime/main.cpp").unlink()
        (package / "sdk/demo.py").unlink()
        (out / creator).unlink()
        (package / creator).unlink()
        build()
        for root in (out, package):
            check_launcher(root)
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
