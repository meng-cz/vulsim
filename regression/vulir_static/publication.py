"""A06/A07: inspect real capture, readback and generation boundaries."""
import shutil
import subprocess

from negative import contents
import static_checks as checks
from tools import design_routes as routes

CAPTURE = "analyze,capture"


def probe(work, mode, route, draft, out, calls, diagnostic=None, extra=()):
    command = [routes.BIN / "vulstatic_publication", mode, route, draft, out, *extra]
    before = set(work.iterdir())
    result = subprocess.run(command, cwd=work, env=routes.environment(work), text=True, capture_output=True)
    assert result.returncode == (1 if diagnostic else 0), result
    assert result.stdout.strip() == calls, result
    if diagnostic:
        assert diagnostic in result.stderr, result
        assert set(work.iterdir()) == before, result
    assert not list((work / "tmp").iterdir()), result


def version_identity(work):
    design = shutil.copytree((routes.ROOT / routes.PRODCON).parent, work / "versions")
    consumer = design / "Consumer.vul"
    separator = "VERSION(always_ready)"
    selected, unused = consumer.read_text().split(separator)
    old, new = "sum.setnext(sum + d);", "sum.setnext(sum - d);"
    assert "VERSION(even_ready)" in selected and selected.count(old) == unused.count(old) == 1
    baseline = checks.manifest(work / "candidate-sim")["snapshotId"]
    for label, first, second in (("inactive", selected, unused.replace(old, new)),
                                 ("active", selected.replace(old, new), unused)):
        consumer.write_text(first + separator + second)
        draft, candidate = work / (label + ".json"), work / label
        routes.invoke(work, routes.BIN / "vulcpp2ir", "-m", design / "Main.utb", "-o", draft)
        routes.invoke(work, routes.BIN / "vulir2static", "--ir", draft, "--backend", "sim", "-o", candidate)
        identity = checks.manifest(candidate)["snapshotId"]
        assert (identity == baseline) == (label == "inactive"), (label, baseline, identity)
        print(f"A07 {label} version edit {identity}", flush=True)


def run(work, lite):
    (work / "tmp").mkdir()
    draft = work / "project.json"
    routes.invoke(work, routes.BIN / "vulcpp2ir", "-m", routes.ROOT / routes.PRODCON, "-o", draft)
    original = draft.read_bytes()
    for route in routes.BACKENDS:
        candidate = work / ("candidate-" + route)
        published = work / ("published-" + route)
        generated = work / ("generated-" + route)
        trial = f"{CAPTURE},read,{route}"
        probe(work, "candidate", route, draft, candidate, CAPTURE)
        saved = contents(candidate)
        # A failed trial must leave an existing empty destination untouched,
        # even after the backend has begun writing a partial artifact.
        published.mkdir()
        identity = published.stat().st_ino
        probe(work, "fail", route, draft, published, trial, "IR_GENERATION: injected backend failure")
        assert published.stat().st_ino == identity and not list(published.iterdir())
        assert contents(candidate) == saved and draft.read_bytes() == original
        probe(work, "publish", route, draft, published, trial)
        assert contents(published) == saved
        probe(work, "generate", route, draft, generated, f"{CAPTURE},{route}")
        routes.artifacts(generated, route)
        print(f"A06 {route} {checks.manifest(candidate)['snapshotId']} candidate={CAPTURE} "
              f"publish={trial} generate={CAPTURE},{route}", flush=True)

    version_identity(work)
    bad = work / "rejected"
    probe(work, "substitute", "sim", draft, bad, CAPTURE + ",read", "IR_ID at /snapshotId:",
          (work / "candidate-rtl",))
    for mode, diagnostic in (
        ("stale", "IR_STALE:"),
        ("timing", "IR_JSON at /inputs/timing:"),
        ("blob", "IR_IO at /files/"),
        ("code", "IR_JSON at /driver/simulation/code/text:"),
        ("schedule", "IR_STAGE at /execution/domains/0/updates/0/order:"),
        ("connection", "IR_CONNECT at /instances/0/connections/0/to/port:"),
    ):
        probe(work, mode, "rtl" if mode == "timing" else "sim", draft, bad, CAPTURE, diagnostic)
    assert not bad.exists() and draft.read_bytes() == original
