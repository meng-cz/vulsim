"""Exercise public CMake targets from a checkout without tools or submodules."""
from pathlib import Path
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "regression/vulir_static"))
from profiles import checkout as copy_sources


def run(profile, checkout, out, jobs):
    source = checkout / "regression/vulcore_consumer"
    build = out / profile
    with (out / f"{profile}.log").open("w") as log:
        configure = ["cmake", "-G", "Unix Makefiles", "-S", source, "-B", build,
                     "-DVUL_BUILD_PROFILE=" + profile, "-DCMAKE_DISABLE_FIND_PACKAGE_Curses=ON"]
        print(*configure, file=log, flush=True)
        subprocess.run(configure, stdout=log, stderr=subprocess.STDOUT, check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", str(jobs), "--verbose"],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    subprocess.run([build / "external_model"], check=True)
    if profile == "MODEL":
        cache = (build / "CMakeCache.txt").read_text()
        assert all(key not in cache for key in ["LLVM_DIR:", "LIBCLANG_LIBRARY:", "OPENSSL_CRYPTO_LIBRARY:"])
    else:
        producer = ROOT / "build/vulir_producer"
        if producer.exists():
            case = out / "test"
            subprocess.run([producer, out, case, "counter13", "rtl"], cwd=ROOT, check=True)
            actual = subprocess.check_output([build / "external_core", case / "snapshot"], cwd=out)
            assert json.loads(actual) == json.loads((case / "reference.json").read_text())
    consumers = ["external_model"] if profile == "MODEL" else ["external_model", "external_core"]
    for consumer in consumers:
        link = build / f"CMakeFiles/{consumer}.dir/link.txt"
        assert not any(dep in link.read_text() for dep in
                       ("vulcpp_frontend", "vuldriver", "vulrtl_backend", "vulsim_backend", "rtlzz/", "curses"))
    print(profile, "PASS", flush=True)


if __name__ == "__main__":
    jobs = int(os.getenv("VUL_REGRESSION_JOBS", "4"))
    if jobs < 1:
        raise ValueError("expected positive VUL_REGRESSION_JOBS")
    out = ROOT / "build/regression/profiles"
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="vul-profiles-") as tmp:
        for profile in ("MODEL", "CORE"):
            checkout = Path(tmp) / profile
            files = copy_sources(checkout, profile)
            (out / f"{profile}.sources.txt").write_text("\n".join(files) + "\n")
            source = checkout / "regression/vulcore_consumer"
            source.mkdir(parents=True)
            for name in ("CMakeLists.txt", "model.cpp", "consumer.cpp"):
                shutil.copy(Path(__file__).with_name(name), source)
            build = checkout / ("out-" + profile)
            build.mkdir()
            try:
                run(profile, checkout, build, jobs)
            finally:
                shutil.copy(build / f"{profile}.log", out)
