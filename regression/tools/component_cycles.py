"""P3/P4 reference components: independent scoreboards and event stream diffs."""
from itertools import zip_longest
import json
import os

from .cxx import compiler_env


def _matrix(ctx, name, case, *, extra=(), overrides=None):
    library = ctx.root / "example-component"
    main = (ctx.root / "example/component_v1/delay" if name == "DelayLine"
            else library / name / "tests") / "Main.utb"
    configs = [(route, (overrides or {}).get(route, "generic")) for route in ctx.backends]
    configs.extend((route, vendor) for route, vendor in extra if route in ctx.backends)
    seeds = [ctx.seed] if ctx.lite else [ctx.seed, ctx.seed + 1, ctx.seed + 2]
    cycles = 48 if ctx.lite else 1000
    ctx.metrics.update(component=name, seeds=seeds, random_cycles=cycles)
    reference = {}
    for route, vendor in configs:
        label = f"{route}-{vendor}"
        out = ctx.tmp / label
        cmd = ["build/vulsimgen" if route == "sim" else "build/vulrtlgen",
               "-m", main, "-C", library, "--vendor", vendor, "-o", out,
               "--trust", library, "--cache", ctx.tmp / "cache"]
        if route == "circt":
            cmd.append("--circt")
        ctx.run(*cmd)
        for index, seed in enumerate(seeds):
            # Compile once per target and reuse the same executable for all seeds.
            if index == 0:
                run = ["bash", out / "run.sh"]
            env = compiler_env(VUL_SEED=str(seed), VUL_CYCLES=str(cycles))
            try:
                log = ctx.run(*run, cwd=out, env=env)
            except AssertionError as err:
                raise AssertionError(f"{name} {label} seed={seed}: python3 "
                                     f"regression/generator_components_v1.py --case {case} "
                                     f"--seed {seed}\n{err}") from err
            run = [out / "Main" if route == "sim" else out / "obj_dir/VTop_sim_top"]
            events = [line for line in log.splitlines() if line.startswith("EVENT ")]
            assert f"{name} PASS" in log and len(events) >= cycles, log[-1024:]
            expected = reference.setdefault(seed, events)
            for i, (left, right) in enumerate(zip_longest(expected, events)):
                if left != right:
                    start = max(i-3, 0)
                    raise AssertionError(
                        f"E_TIMING {name} {label} seed={seed} first mismatch: {left} vs {right}\n"
                        f"sim {expected[start:i+4]}\n{label} {events[start:i+4]}\n"
                        f"python3 regression/generator_components_v1.py --case {case} --seed {seed}")
        ctx.metrics[label] = len(events)


def _release(ctx, name, vendor="generic"):
    """Lint a relocated export. Do not add the development library to Verilator."""
    if ctx.lite:
        return
    library = ctx.root / "example-component"
    out = ctx.tmp / "release"
    export = ctx.tmp / "deploy"
    cmd = ["build/vulrtlgen", "-t", library / name / "tests/Top.vul", "-C", library,
           "--vendor", vendor, "-o", out, "--release", "--trust", library,
           "--cache", ctx.tmp / "cache"]
    if ctx.circt and name == "BankedMemory":
        cmd.append("--circt")
    ctx.run(*cmd)
    out.rename(export)
    assert not list(export.rglob("*.cpp"))
    files = sorted(p.relative_to(export) for p in export.rglob("*.sv"))
    if name == "FIFO":
        assert sum(f.name == "FIFO.sv" for f in files) == 1
    ctx.run("verilator", "--lint-only", "--top-module", "Top_top", *files, cwd=export)


def A32(ctx):
    # Keep all 12 shapes and both generator products on every edit. Synthesizing
    # the generated tree on both RTL routes is the expensive full-only axis.
    if ctx.lite:
        _matrix(ctx, "ReductionTree", "A32", overrides={"rtl": "generatedsv"})
    else:
        _matrix(ctx, "ReductionTree", "A32", extra=[("rtl", "generatedsv"), ("circt", "generatedsv")])
    _release(ctx, "ReductionTree", "generatedsv")


def A41(ctx):
    routes = ["sim"] if ctx.lite else ctx.backends
    _matrix(ctx, "FIFO", "A41", extra=[(route, "nativevul") for route in routes])
    _release(ctx, "FIFO")


def A42(ctx):
    _matrix(ctx, "BankedMemory", "A42")
    _release(ctx, "BankedMemory")


def A44(ctx):
    _matrix(ctx, "DelayLine", "A44")
    library = ctx.root / "example-component"
    # Exercise the author CLI and the mixed VUL/SV dynamic interface package.
    cycles = 48 if ctx.lite else 1000
    flags = [] if ctx.circt else ["--no-circt"]
    result = json.loads(ctx.run("build/vulcomp", "test" if ctx.lite else "diff",
                                "GeneratedCounter", "-C", library, "--json",
                                "--trust", library / "GeneratedCounter", "--seed", str(ctx.seed),
                                "--cycles", str(cycles), *flags))
    assert result["status"] == "PASS" and result["events"] == 2*(cycles+8), result
    assert result["backends"] == (["sim"] if ctx.lite else
                                  ["sim", "rtl"] + (["circt"] if ctx.circt else []))
    ctx.metrics["GeneratedCounter"] = result
    main = library / "BankedMemory/tests/Main.utb"
    out = ctx.tmp / "faults"
    ctx.run("build/vulsimgen", "-m", main, "-C", library, "--trust", library,
            "--cache", ctx.tmp / "cache", "-o", out)
    ctx.run("bash", out / "build.sh")
    for fault, cycle, port in [("latency", 18, "responses[0]"), ("arbitration", 17, "issue")]:
        log = ctx.run(out / "Main", cwd=out, error="E_TIMING BankedMemory",
                      env=dict(os.environ, VUL_FAULT=fault, VUL_SEED=str(ctx.seed)))
        assert f"cycle={cycle} top.memory.{port}" in log.split("E_TIMING")[-1], log[-1000:]
