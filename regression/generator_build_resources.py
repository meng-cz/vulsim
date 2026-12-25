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
foreach(tool IN ITEMS vulsimgen vulrtlgen vulcomp-core vul-comp-creater vul-signal-tracer)
    add_executable(${tool} ${tool}.c)
endforeach()
include(cmake/stage_assets.cmake)
""")
        for tool in ("vulsimgen", "vulrtlgen", "vulcomp-core", "vul-comp-creater", "vul-signal-tracer"):
            write(tool + ".c", "int main(void) { return 0; }\n")
        write("tools/vulcomp", "#!/bin/sh\nexit 0\n").chmod(0o755)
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

        configure()
        build("--target", "vulsimgen")
        assert (out / "vullib/runtime/main.cpp").exists()
        assert (out / "config/profile.json").exists()
        assert os.access(out / "vulcomp", os.X_OK)
        assert (out / "vul_pipeline_profile.py").is_file()
        build("--target", "copy_install_dir")
        for root in (out, package):
            assert not (root / "vullib/runtime/test.txt").exists()
            assert (root / "vul_pipeline_profile.py").read_text() == "pass\n"
            assert os.access(root / "vulcomp", os.X_OK) and os.access(root / "vulsimgen", os.X_OK)
            assert (root / "userguide/nested/demo.md").read_text() == (
                "[a](../../sdk/demo.py) [b](../../doc/component/index.md)")
            assert (root / "doc/component/index.md").read_text() == "[b](../../userguide/nested/demo.md)"
            assert (root / old.relative_to(src)).is_file()
            (root / "example/local.txt").write_text("keep me")

        # A normal regression invocation also runs cmake -S/-B before building.
        def timestamps():
            return {p: p.stat().st_mtime_ns for p in package.rglob("*") if p.is_file()}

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
        build()
        for root in (out, package):
            assert (root / "vullib/runtime/main.cpp").read_text() == "// runtime\n"
            assert (root / "vullib/extra/header.hpp").exists()
            assert (root / "sdk/demo.py").read_text() == "pass\n"
            assert (root / "example/case A/Main.utb").read_text() == "changed\n"
            assert (root / "example/local.txt").read_text() == "keep me"
            assert not (root / old.relative_to(src)).exists()
        assert subprocess.run([package / "vulrtlgen"]).returncode == 1
        for name in ("vulsimgen", "userguide/nested/demo.md", "vulcomp_helper.py"):
            assert before[package / name] == (package / name).stat().st_mtime_ns


check("Unix Makefiles")
if shutil.which("ninja"):
    check("Ninja")
