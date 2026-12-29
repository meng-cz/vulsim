"""A07: recheck the selected ZIP, even when its private extraction is unchanged."""
import shutil
import subprocess
from zipfile import ZipFile

import static_checks as checks
import units
from tools.cxx import compiler
from tools.design_routes import BIN, ROOT, environment, invoke


def archive(path, package, edited=False):
    with ZipFile(path, "w") as output:
        for file in package.rglob("*"):
            if file.is_file():
                name = file.relative_to(package).as_posix()
                data = file.read_bytes()
                if package.name == "FIFO" and name == "sim/FIFO.hpp":
                    data = b"#define FIFO_MODEL_PRESENT 1\n" + data
                if edited and name == "interface.vul":
                    data += b"\n"
                output.writestr(name, data)


def run(work):
    (work / "tmp").mkdir(parents=True)
    design = shutil.copytree((ROOT / units.FIFO).parent, work / "design")
    main = design / "Main.utb"
    main.write_text("#include <archive.hpp>\n" + main.read_text())
    # A selected C++ model precedes the user's headers in the declaration
    # chain. Its macro must be visible in both driver preprocessing passes.
    (work / "archive.hpp").write_text(
        '#ifdef FIFO_MODEL_PRESENT\n#include "model_dep.hpp"\n#else\n#error missing FIFO model\n#endif\n')
    (work / "model_dep.hpp").write_text("static_assert(true);\n")
    draft = work / "project.json"
    invoke(work, BIN / "vulcpp2ir", "-m", main, "-o", draft)
    packages = ROOT / "example-component"
    binding = units.export(work, "FIFO", "interface", "interface.vul", file=packages / "FIFO/interface.vul")
    selected, unused = work / "FIFO.vulcomp", work / "StepCounter.vulcomp"
    for path in (selected, unused):
        archive(path, packages / path.stem)
    args = ["--ir", draft, "--backend", "sim", "-c", selected, "-c", unused]
    baseline = work / "published"
    invoke(work, BIN / "vulbuild", *args, "--emit-static", "-o", baseline)
    doc = checks.manifest(baseline)
    headers = [checks.ref(doc["files"], ref)["path"] for ref in doc["inputs"]["driverHeaders"]]
    assert headers == ["archive.hpp", "model_dep.hpp"], headers

    # Driver preprocessing runs after package loading. Replace the archive once
    # at that boundary so that the test does not depend on filesystem timing.
    wrapper = work / "compiler"
    wrapper.write_text("""#!/bin/sh
set -e
if [ -f "$REPLACEMENT" ]; then mv "$REPLACEMENT" "$ARCHIVE"; fi
exec "$DRIVER" "$@"
""")
    wrapper.chmod(0o755)
    replacement = work / "replacement.vulcomp"
    for name, path, cmd in (
        ("inactive", unused, [BIN / "vulir2static", "--unit-binding", binding]),
        ("candidate", selected, [BIN / "vulir2static", "--unit-binding", binding]),
        ("publication", selected, [BIN / "vulbuild", "--emit-static"]),
    ):
        archive(path, packages / path.stem)
        archive(replacement, packages / path.stem, edited=True)
        env = dict(environment(work), VUL_CXX=str(wrapper), DRIVER=compiler(),
                   REPLACEMENT=str(replacement), ARCHIVE=str(path))
        dest = work / name
        result = subprocess.run([*cmd, *args, "-o", dest], cwd=work, env=env, capture_output=True, text=True)
        assert not replacement.exists(), result
        if path == unused:
            assert result.returncode == 0, result
            units.compare(dest, baseline, "sim", result.stdout)
        else:
            assert result.returncode == 1 and not dest.exists(), result
            assert "IR_STALE" in result.stderr and selected.name in result.stderr, result
