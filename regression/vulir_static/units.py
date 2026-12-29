"""Component Draft bindings and standalone Static candidate parity."""
from hashlib import sha256
import json
import os
import shutil
import subprocess

import static_checks as checks
from negative import contents
from tools import design_routes as routes
from vulir_replay import prepare as prepare_fixture

BIN = routes.BIN
FIFO = "example/component_v1/typed_fifo/Main.utb"
VARIANTS = "example/component_variants/Main.utb"


def export(work, package, role, source, *, name=None, implementation=None, key=None, file=None,
           tool=BIN / "vulcpp2ir"):
    """Supply explicit host identities. Check the producer's actual byte digests."""
    name = name or package
    file = file or work / "library" / package / source
    stem = "-".join(filter(None, (package, role, name, implementation, key)))
    binding = work / (stem + ".binding.json")
    draft = work / (stem + ".vulir.json")
    args = [tool, "--unit", file, "--role", role, "--package", package,
            "--unit-name", name, "--logical-path", source, "--binding-out", binding, "-o", draft]
    if implementation:
        args.extend(["--implementation", implementation])
    if key:
        args.extend(["--semantic-key", key])
    routes.invoke(work, *args)
    record = json.loads(binding.read_bytes())
    assert record["sourceDigest"] == sha256(file.read_bytes()).hexdigest()
    assert record["draftDigest"] == sha256(draft.read_bytes()).hexdigest()
    assert (record["package"], record["role"], record["name"], record["source"]) == (package, role, name, source)
    assert record.get("implementation") == implementation and record.get("semanticKey") == key
    unit, = json.loads(draft.read_bytes())["document"]["units"]
    assert unit.get("name", "") == ("" if role == "header" else name)
    return binding


def prepare(work, case, original=False):
    """Preconvert exactly the package sources in each matrix fixture."""
    single = {"example/component_v1/regfile/Main.utb": "RegFile",
              "example/component_v1/delay/Main.utb": "DelayLine"}
    if case == routes.SIM_ONLY and not original:
        single[case] = "SimCounter"
    if case in single:
        pkg = single[case]
        source = pkg + ".vul"
        file = (work if case == routes.SIM_ONLY else work / "library") / source
        return [export(work, pkg, role, source, file=file) for role in ("preview", "module")]
    if case == FIFO:
        return [export(work, "FIFO", "interface", "interface.vul")]
    legacy = {"example/component_async/Main.utb": "AsyncRelay", "example/component_relay/Main.utb": "OffsetRelay",
              VARIANTS: "StepCounter", routes.SIM_ONLY: "SimCounter"}
    if case not in legacy:
        return []
    pkg = legacy[case]
    result = [export(work, pkg, "header", "header.uh"), export(work, pkg, "interface", "interface.vul")]
    names = ("Constant", "Counting") if case == VARIANTS else (pkg,)
    for i, name in enumerate(names):
        result.append(export(work, pkg, "implementation", f"sim/{name}.vul", implementation=f"simulation_{i}"))
    if pkg in ("OffsetRelay", "StepCounter"):
        child = "RelayAdder" if pkg == "OffsetRelay" else "Accumulator"
        result.append(export(work, pkg, "module", f"sim/{child}.vul", name=child,
                             implementation="simulation_0" if pkg == "OffsetRelay" else "simulation_1"))
    return result


def arguments(bindings):
    return [arg for file in bindings for arg in ("--unit-binding", file)]


def compare(candidate, published, route, stdout):
    left, right = checks.manifest(candidate), checks.manifest(published)
    assert stdout.strip() == f"Valid {route} {left['snapshotId']}", stdout
    assert left == right, (left["snapshotId"], right["snapshotId"])
    # Compare every file, including manifest encoding, blobs, optional debug
    # data and executable bits. Do not apply generated source normalization.
    routes.check_match(contents(candidate), contents(published))
    return left


def reject(work, args, *messages, output=None, tool=BIN / "vulir2static", env=None):
    out = output or work / "rejected"
    prior = contents(out) if out.exists() else None
    result = subprocess.run([tool, *args, "-o", out], cwd=work,
                            env=env or routes.environment(work), text=True, capture_output=True)
    assert result.returncode > 0 and result.stderr and not result.stdout, result
    for message in messages:
        assert message in result.stderr, (message, result.stderr)
    assert (contents(out) == prior if prior is not None else not out.exists()), out
    return result.stderr


def fifo(work):
    work.mkdir()
    source, _ = routes.prepare(work, FIFO, False)
    draft = work / "design.json"
    routes.convert(work, FIFO, draft)
    binding, = prepare(work, FIFO)
    shutil.rmtree(source)
    args = ["--ir", draft, "--backend", "sim", "-C", work / "library"]
    bound = [*args, *arguments([binding])]
    candidate = work / "candidate"
    routes.invoke(work, BIN / "vulir2static", *bound, "-o", candidate)
    checks.check(FIFO, checks.manifest(candidate), "sim")
    # The native VUL fallback is inactive. Even a missing Draft for that
    # implementation must not change the selected C++ model or its snapshot.
    inactive = export(work, "FIFO", "implementation", "FIFO.vul", implementation="shared")
    (work / json.loads(inactive.read_bytes())["draft"]).unlink()
    extra = work / "inactive"
    stdout = routes.invoke(work, BIN / "vulir2static", *bound, *arguments([inactive]), "-o", extra)
    compare(extra, candidate, "sim", stdout)
    reject(work, args, "IR_PROVIDER", "FIFO", "interface", "--unit-binding")
    # Supplying even one binding opts the combined host into data-only
    # package loading for ordinary generation as well as publication.
    for flags in ([], ["--emit-static"]):
        reject(work, [*args, *flags, *arguments([inactive])], "IR_PROVIDER", "FIFO", "interface",
               "--unit-binding", tool=BIN / "vulbuild")
    reject(work, [*bound, *arguments([binding])], "IR_BIND", "Duplicate binding")
    reject(work, bound, "empty output directory", output=candidate)
    reject(work, bound, "snapshot", output=candidate / "nested")
    reject(work, bound, "component", output=work / "library/FIFO/nested")
    for flag in ("--ir", "--backend", "--out", "--config-dir", "--vullib", "--cache", "--export-missing-unit"):
        extra = [flag, "unused"] * (1 if flag in ("--ir", "--backend", "--out") else 2)
        reject(work, [*bound, *extra], "Duplicate option")
    for flag in ("--snapshot", "--static", "--main", "--top", "--project", "--emit-static", "--release"):
        reject(work, [*bound, flag, "unused"], "Unknown option", flag)
    for flag in ("--header", "--asset"):
        reject(work, [*bound, flag, "slot=a", flag, "slot=b"], "IR_BIND", "Duplicate")
    request = work / "request"
    flag = "--export-missing-unit"
    reject(work, [*args, flag, request], "Unknown option", flag, tool=BIN / "vulbuild")
    reject(work, [*args, flag, request], "overlaps candidate", output=request / "candidate")
    reject(work, [*args, flag, request / "nested"], "overlaps candidate", output=request)
    reject(work, [*args, flag, request], "overlaps candidate", output=request)
    reject(work, [*args, flag, request, "--cache", request / "cache"], "overlaps component cache")
    cache = work / "tmp" / f"vulcomp-cache-{os.geteuid()}"
    reject(work, [*args, flag, cache / "request"], "overlaps component cache")
    assert not cache.exists()
    reject(work, [*args, flag, work / "library/FIFO/request"], "component package")
    reject(work, [*args, flag, candidate / "request"], "snapshot")
    assert not request.exists()
    request.mkdir()
    reject(work, [*args, flag, request], "Expected a new request directory")
    assert not list(request.iterdir())
    request.rmdir()
    reject(work, [*args, flag, request], "IR_PROVIDER", "FIFO")
    data = contents(request)
    assert (request / "unit.vul").read_bytes() == (work / "library/FIFO/interface.vul").read_bytes()
    reject(work, [*args, flag, request], "empty output directory")
    assert contents(request) == data
    reject(work, ["--backend", "sim"], "Expected --ir")
    reject(work, ["--ir", draft, "--backend", "invalid"], "Expected backend")
    record = json.loads(binding.read_bytes())
    unit_file = work / record["draft"]
    reject(work, ["--ir", unit_file, "--backend", "sim"], "IR_ENTRY")
    fake = work / "fake.json"
    bad = [*args, *arguments([fake])]
    for field, value, reason in (
            ("version", True, "IR_IMPORT"), ("role", "header", "IR_IMPORT"), ("role", "harness", "IR_IMPORT"),
            ("name", "Other", "IR_IMPORT"), ("draft", str(unit_file), "IR_IMPORT"),
            ("source", "../interface.vul", "IR_IMPORT"), ("source", "other.vul", "IR_PROVIDER"),
            ("sourceDigest", "0" * 64, "IR_STALE"), ("draftDigest", "0" * 64, "IR_STALE"),
            ("draftDigest", "A" * 64, "IR_IMPORT"), ("implementation", "wrong", "IR_IMPORT")):
        fake.write_text(json.dumps({**record, field: value}))
        expected = "/version" if field == "version" else "/role" if value == "harness" else "FIFO"
        reject(work, bad, reason, expected)
    fake.write_text('{"version":1,"version":1}')
    reject(work, bad, "IR_JSON", "/version", "Duplicate key")
    for field, value in (("name", "Other"), ("kind", "module"), ("entry", {"top": "FIFO"})):
        altered = json.loads(unit_file.read_bytes())
        doc = altered["document"]
        if field == "entry":
            doc["entry"] = value
        else:
            doc["units"][0][field] = value
        path = work / "changed.json"
        path.write_text(json.dumps(altered))
        fake.write_text(json.dumps({**record, "draft": path.name, "draftDigest": sha256(path.read_bytes()).hexdigest()}))
        reject(work, bad, "IR_ENTRY" if field == "entry" else "IR_IMPORT", "/document/", "FIFO")
    # A selected source may change even if the binding and unit file still agree.
    source = work / "library/FIFO/interface.vul"
    source.write_bytes(source.read_bytes() + b"\n")
    stale = work / "stale"
    reject(work, [*bound, flag, stale], "IR_STALE", "/sourceDigest", "FIFO")
    assert not stale.exists()

    # A static package can choose the same directory name as a generator.
    static = source.parent / "described/interface.vul"
    static.parent.mkdir()
    source.rename(static)
    manifest = source.parent / "manifest.json"
    data = json.loads(manifest.read_bytes())
    data["interface"] = "described/interface.vul"
    manifest.write_text(json.dumps(data))
    binding = export(work, "FIFO", "interface", data["interface"])
    published, snapshot = work / "static-published", work / "static-snapshot"
    routes.invoke(work, BIN / "vulbuild", *args, "--emit-static", "-o", published)
    stdout = routes.invoke(work, BIN / "vulir2static", *args, *arguments([binding]), "-o", snapshot)
    compare(snapshot, published, "sim", stdout)


def private_units(work):
    prepare_fixture(work, "component_variants")
    (work / "tmp").mkdir()
    draft = work / "design.json"
    routes.invoke(work, BIN / "vulcpp2ir", "-m", work / "design/Main.utb", "-o", draft)
    shutil.rmtree(work / "design")
    pkg = "StepCounter"
    child = work / "library" / pkg / "sim/private/Accumulator.vul"
    child.write_text("ROM(outer, 8, 2, init=../table.hex);\n" +
                     child.read_text().replace("init=table.hex", "init=./table.hex"))
    args = ["--ir", draft, "--backend", "sim", "-C", work / "library"]
    request = work / "header-request"
    reject(work, [*args, "--export-missing-unit", request], "IR_PROVIDER", pkg, "header")
    assert (request / "unit.uh").read_bytes() == (work / "library" / pkg / "header.uh").read_bytes()
    header = bind_request(work, request, BIN / "vulcpp2ir")
    bindings = [header, export(work, pkg, "interface", "interface.vul"),
                export(work, pkg, "implementation", "sim/Constant.vul", implementation="simulation_0"),
                export(work, pkg, "implementation", "sim/Counting.vul", implementation="simulation_1")]
    for wrong in ([], [export(work, pkg, "module", "sim/private/Accumulator.vul",
                              name="Accumulator", implementation="simulation_0")]):
        reject(work, [*args, *arguments(bindings + wrong)], "IR_PROVIDER", pkg, "Accumulator", "simulation_1")
    bindings.append(export(work, pkg, "module", "sim/private/Accumulator.vul",
                           name="Accumulator", implementation="simulation_1"))
    record = json.loads(bindings[-1].read_bytes())
    assert set(record["assets"].values()) == {"../table.hex", "./table.hex"}
    fake = work / "forged.json"
    bad = [*args, *arguments([*bindings[:-1], fake])]
    for name in ("/table.hex", "../../../table.hex", "C:/table.hex", "x//table.hex",
                 "bad\x00/../table.hex", "bad\t/../table.hex", "bad\\dir/../table.hex", "table.hex/.."):
        fake.write_text(json.dumps({**record, "assets": dict.fromkeys(record["assets"], name)}))
        reject(work, bad, "IR_IMPORT", "/assets")
    fake.write_text(json.dumps({**record, "simulationHeaders": ["../../../escape.hpp"]}))
    reject(work, bad, "IR_IMPORT", "/simulationHeaders/0")
    published, candidate = work / "published", work / "candidate"
    routes.invoke(work, BIN / "vulbuild", *args, "--emit-static", "-o", published)
    stdout = routes.invoke(work, BIN / "vulir2static", *args, *arguments(bindings), "-o", candidate)
    doc = compare(candidate, published, "sim", stdout)
    checks.variants(doc)
    roms = {row["path"]: row["digest"] for row in doc["files"] if row["role"] == "rom"}
    assert roms == {"components/StepCounter/sim/table.hex": sha256(b"11\n").hexdigest(),
                    "components/StepCounter/sim/private/table.hex": sha256(b"22\n").hexdigest()}


def bind_request(work, request, frontend):
    """Feed only the machine-readable identity and exported bytes to the separate frontend."""
    record = json.loads((request / "request.json").read_bytes())
    assert record["version"] == 1
    artifact = "unit.uh" if record["role"] == "header" else "unit.vul"
    assert record["artifact"] == artifact and {f.name for f in request.iterdir()} == {"request.json", artifact}
    file = request / artifact
    assert not file.is_symlink() and not file.stat().st_mode & 0o111
    assert record["sourceDigest"] == sha256(file.read_bytes()).hexdigest()
    binding = export(work, record["package"], record["role"], record["source"], name=record["name"],
                     implementation=record.get("implementation"), key=record.get("semanticKey"),
                     file=file, tool=frontend)
    bound = json.loads(binding.read_bytes())
    assert record == {k: v for k, v in bound.items() if k not in
                      ("draft", "draftDigest", "assets", "simulationHeaders")} | {"artifact": artifact}
    return binding


def setup_dynamic(work, frontend):
    prepare_fixture(work, "generated")
    (work / "tmp").mkdir()
    routes.invoke(work, frontend, "-m", work / "design/Main.utb", "-o", work / "design.json")
    shutil.rmtree(work / "design")


def capture_dynamic(work, frontend, middle, candidate, env=None):
    """Start without bindings. The middle layer never receives the frontend location."""
    env = (env or routes.environment(work)).copy()
    env.pop("VULCOMP_FAILURE_DIR", None)
    pkg = "GeneratedCounter"
    package = work / "library" / pkg
    args = ["--ir", work / "design.json", "--backend", "sim", "-c", package, "--cache", work / "first"]
    trust = ["--trust", package]
    bindings, descriptions, bodies = [], {}, {}
    log = []
    for i in range(5):
        request = work / "requests" / str(i)
        command = [*args, *trust, *arguments(bindings), "--export-missing-unit", request]
        error = reject(work, command, "IR_PROVIDER", pkg, output=candidate, tool=middle, env=env)
        log.append(error)
        binding = bind_request(work, request, frontend)
        record = json.loads(binding.read_bytes())
        assert record["package"] == record["name"] == pkg and binding not in bindings
        if not i:
            assert record["source"] == "schema.vul" and record["role"] == "interface" and "semanticKey" not in record
        elif record["role"] == "interface":
            key = record["semanticKey"]
            assert record["source"] == f"described/{key}.vul"
            descriptions[key] = binding
        else:
            assert record["role"] == "implementation" and record["implementation"] == "sim"
            bodies[record["semanticKey"]] = binding
        bindings.append(binding)
    assert len(descriptions) == len(bodies) == 2
    shutil.rmtree(work / "requests")
    final = work / "unused"
    result = subprocess.run([middle, *args, *trust, *arguments(bindings), "--export-missing-unit", final,
                             "-o", candidate], cwd=work, env=env, text=True, capture_output=True)
    assert result.returncode == 0 and not final.exists(), result
    assert result.stdout.strip() == "Valid sim " + checks.manifest(candidate)["snapshotId"]
    (candidate.parent / "capture.log").write_text("".join(log) + result.stdout + result.stderr)
    return bindings, descriptions, result.stdout


def dynamic(work):
    setup_dynamic(work, BIN / "vulcpp2ir")
    published, candidate = work / "published", work / "candidate"
    bindings, descriptions, stdout = capture_dynamic(work, BIN / "vulcpp2ir", BIN / "vulir2static", candidate)
    schema_binding = bindings[0]
    pkg = "GeneratedCounter"
    package = work / "library" / pkg
    args = ["--ir", work / "design.json", "--backend", "sim", "-c", package]
    trust = ["--trust", package]
    # Only now compare against a separate FULL publication, with its own cache.
    routes.invoke(work, BIN / "vulbuild", *args, *trust, "--cache", work / "reference", "--emit-static", "-o", published)
    compare(candidate, published, "sim", stdout)
    shutil.rmtree(work / "first")
    args += ["--cache", work / "second"]
    forbidden = work / "forbidden"
    untrusted = [*args, *arguments(bindings), "--export-missing-unit", forbidden]
    reject(work, untrusted, "not trusted", pkg)
    assert not forbidden.exists()
    reject(work, [*args, *trust, *arguments([schema_binding])], "IR_PROVIDER", pkg, "described/", "semanticKey")
    key, file = next(iter(descriptions.items()))
    record = json.loads(file.read_bytes())
    wrong = work / "wrong-key.json"
    wrong.write_text(json.dumps({**record, "semanticKey": "0" * 64}))
    reject(work, [*args, *trust, *arguments([wrong]), "--export-missing-unit", forbidden], "IR_IMPORT", "/semanticKey")
    assert not forbidden.exists()
    missing = [f for f in bindings if f != file]
    reject(work, [*args, *trust, *arguments(missing)], "IR_PROVIDER", key)
    del record["semanticKey"]
    wrong.write_text(json.dumps(record))
    reject(work, [*args, *trust, *arguments([*missing, wrong])], "IR_PROVIDER", key)
    reject(work, [*args, *trust, *arguments([schema_binding, *descriptions.values()])],
           "IR_PROVIDER", "implementation=sim", "semanticKey")
    for output in (work / "cold", work / "warm"):
        stdout = routes.invoke(work, BIN / "vulir2static", *args, *trust, *arguments(bindings), "-o", output)
        compare(output, published, "sim", stdout)
    reject(work, untrusted, "not trusted", pkg)
    assert not forbidden.exists()
    # Even on a warm hit a missing generated interface needs authorization.
    partial = [*args, *arguments(missing), "--export-missing-unit", forbidden]
    reject(work, partial, "not trusted", pkg)
    assert not forbidden.exists()
    requested = work / "requested"
    reject(work, [*args, *trust, *arguments(missing), "--export-missing-unit", requested], "IR_PROVIDER", key)
    assert json.loads((requested / "request.json").read_bytes())["semanticKey"] == key
    # The request must describe the selected body, never the supplied wrong identity.
    body = next(f for f in bindings if f != schema_binding and f not in descriptions.values())
    record = json.loads(body.read_bytes())
    wrong.write_text(json.dumps({**record, "implementation": "other"}))
    requested = work / "requested-body"
    partial = [wrong if f == body else f for f in bindings]
    reject(work, [*args, *trust, *arguments(partial), "--export-missing-unit", requested],
           "IR_PROVIDER", "implementation=sim", record["semanticKey"])
    actual = json.loads((requested / "request.json").read_bytes())
    assert actual["implementation"] == "sim" and actual["semanticKey"] == record["semanticKey"]
    assert actual["sourceDigest"] == record["sourceDigest"]


def run(work, lite):
    fifo(work / "fifo")
    if not lite:
        private_units(work / "private")
        dynamic(work / "dynamic")
