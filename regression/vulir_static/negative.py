"""VULIR-Static S06 damaged inputs and S07 wire representations."""

from base64 import b64decode, b64encode
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory

from sample import ROOT, canonical, write_sample
from tools.cxx import compiler, compiler_env

BUILD = ROOT / "build"
CONSUMER = BUILD / "vulstatic_consumer"
READER = BUILD / "vulstatic_read"
LOGIC = "/definitions/0/implementation/logic"
QUERY = LOGIC + "/queries/0/body"


def invoke(*args, error=None):
    with TemporaryDirectory(dir=Path(args[1]).parent if args[0] == CONSUMER else None) as temp:
        result = subprocess.run(args, cwd=ROOT, env=compiler_env(TMPDIR=temp),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if error is None:
        if result.returncode:
            raise AssertionError(f"{args}: {result.stdout}")
    elif result.returncode <= 0 or error not in result.stdout:
        raise AssertionError(f"{args}: expected rejection {error}, got {result.returncode} {result.stdout}")
    return result.stdout


def contents(root):
    return {p.relative_to(root): (p.read_bytes(), p.stat().st_mode & 0o111)
            for p in root.rglob("*") if p.is_file()}


def seal(doc):
    data = dict(doc)
    data.pop("snapshotId")
    data["snapshotId"] = sha256(canonical(data)).hexdigest()
    return canonical(data)


def field(doc, key):
    return int(key) if isinstance(doc, list) else key


class Cases:
    """Always leave the original fixture intact, including when a check fails."""

    def __init__(self, package):
        self.original = package
        self.package = shutil.copytree(package, package.with_suffix(".damaged"))
        self.manifest = self.package / "static.json"
        self.doc = json.loads(self.manifest.read_bytes())
        self.out = package.with_suffix(".rejected")
        self.rejections = 0

    def reject(self, path, code="IR_JSON", raw=None):
        if raw is not None:
            self.manifest.write_bytes(raw)
        before = contents(self.package)
        invoke(READER, self.package, error=f"{code} at {path}:")
        invoke(CONSUMER, self.package, self.out, "--validate", error=f"{code} at {path}:")
        assert not self.out.exists() and contents(self.package) == before
        self.rejections += 1

    def change(self, pointer, value, code="IR_JSON", *, where=None, reseal=True):
        doc = deepcopy(self.doc)
        *keys, last = pointer[1:].split("/")
        node = doc
        for key in keys:
            node = node[field(node, key)]
        node[field(node, last)] = value
        self.reject(where or pointer, code, seal(doc) if reseal else canonical(doc))


def corrupt_sample(case):
    doc = case.doc
    body = doc["definitions"][0]["implementation"]["logic"]["queries"][0]["body"]
    # Decoded text that itself looks like Base64 must remain literal. This is
    # a format-only check, so the synthetic helper is never sent to a backend.
    once = deepcopy(doc)
    once["globals"]["helpers"] = {"code": {"lang": "vulcppb64", "text": "WVE9PQ=="}, "ends": [4]}
    case.manifest.write_bytes(seal(once))
    dump = case.original.with_suffix(".once.json")
    invoke(CONSUMER, case.package, case.out, "--validate", "--dump", dump)
    assert json.loads(dump.read_bytes())["globals"]["helpers"]["code"] == {"lang": "vulcpp", "text": "YQ=="}
    # A version mismatch precedes integrity checks, code decoding follows them.
    for path in ["/version", "/target/emitterABI", "/target/rtlzzABI"]:
        case.change(path, 2, "IR_VERSION", reseal=False)
    case.change("/target/dialect", "unsupported", "IR_VERSION", reseal=False)
    case.change("/target/llvm", "99.0.0", "IR_ID", where="/snapshotId", reseal=False)
    # A reader can inspect and round-trip a package from another toolchain.
    # Only the selected generator enforces the exact LLVM version.
    foreign = deepcopy(doc)
    foreign["target"]["llvm"] = "99.0.0"
    case.manifest.write_bytes(seal(foreign))
    saved = case.original.with_suffix(".foreign")
    invoke(READER, case.package, saved)
    assert contents(saved) == contents(case.package)
    invoke(BUILD / "vulbuild", "--static", saved, "-o", case.out, error="IR_VERSION at /target/llvm:")
    assert not case.out.exists()
    case.rejections += 1
    case.change(QUERY + "/code/lang", "unknown", "IR_ID", where="/snapshotId", reseal=False)
    case.change(QUERY + "/code/text", "%", "IR_ID", where="/snapshotId", reseal=False)
    case.change(QUERY + "/code/lang", "unknown")
    case.change(QUERY + "/code", "return 1;")
    for text in ["YQ", "YQ=\n", "YQ==\n", "YR==", "AA==", "/w==", "A==="]:
        case.change(QUERY + "/code/text", text)
    case.change(QUERY + "/code", {"lang": "vulcpp", "text": "a\0b"}, where=QUERY + "/code/text")
    case.change(QUERY + "/ends/0", 9)
    case.change(QUERY + "/ends/0", 11)
    case.change(QUERY + "/ends", [])
    case.change(QUERY + "/ends", [9, 8, 10], where=QUERY + "/ends/1")
    case.change(QUERY, {"code": {"lang": "vulcpp", "text": "中文"}, "ends": [1, 6]}, where=QUERY + "/ends/0")
    raw = canonical(doc)
    encoded = canonical(body["code"])
    case.reject(QUERY + "/code/text", raw=raw.replace(encoded, b'{"text":"",' + encoded[1:]))

    case.change("/globals/helpers/extra~key", False, where="/globals/helpers/extra~0key")
    case.change("/globals/helpers", {"ends": []}, where="/globals/helpers/code")
    case.change("/globals/helpers/code/text", None)
    case.change("/execution/domains/0/updates", [])
    case.change("/definitions/0/module", "bad name")
    for n in [0, -1, 2**32, 2**64-1, 1.0, True]:
        case.change("/types/0/bits", n)
    for invalid in ["-0", "00", "+3", "1.0", str(-2**63-1), str(2**63)]:
        case.change("/definitions/0/connectionConfig/WIDTH", invalid)
    case.change("/files/0/size", str(2**64))
    case.change("/files/0/size", "0", "IR_IO")
    for path, value in [("/instances/0/definition", "I0"), ("/top", "I00"),
                        ("/instances/0/clock", "C1"), ("/definitions/0/ports/0/result", 0),
                        ("/inputs/runtime/0", "F4294967296")]:
        case.change(path, value, "IR_ID")
    case.change("/definitions", doc["definitions"] * 2, "IR_UNREACHABLE", where="/definitions/1")
    for path in ["/abs", "a\\b", "a/../b", "a//b", "./a", "C:/a", "a/", "a\0b"]:
        case.change("/files/0/path", path)
    case.change("/files/1/path", doc["files"][0]["path"])
    case.change("/files/0/path", "vullib", where="/files/1/path")
    case.manifest.write_bytes(raw)
    blob = case.package / "blobs" / doc["files"][0]["digest"]
    saved = blob.read_bytes()
    blob.write_bytes(saved[:-1] + bytes([saved[-1] ^ 1]))
    case.reject("/files/0/digest", "IR_IO")
    blob.unlink()
    case.reject("/files/0/digest", "IR_NOT_FOUND")
    blob.symlink_to(case.original / "blobs" / blob.name)
    case.reject("/files/0/digest", "IR_NOT_FOUND")
    blob.unlink()
    blob.write_bytes(saved)
    (blob.parent / ("a" * 64)).write_bytes(b"unused")
    case.reject("/files", "IR_IO")
    before = contents(case.original)
    invoke(BUILD / "vulbuild", "--static", case.original, "-o", case.original, error="empty output directory")
    assert contents(case.original) == before


def codes(value, path=""):
    if isinstance(value, dict):
        if set(value) == {"lang", "text"}:
            yield path, value
        else:
            for key, item in value.items():
                yield from codes(item, f"{path}/{key}")
    if isinstance(value, list):
        for i, item in enumerate(value):
            yield from codes(item, f"{path}/{i}")


def plain(code):
    if code["lang"] == "vulcpp":
        return code["text"]
    assert code["lang"] == "vulcppb64"
    return b64decode(code["text"], validate=True).decode()


def encodings(case, seen, lite):
    base = case.original
    doc = deepcopy(case.doc)
    if base.name == "pipeline_callbacks":
        pipes = doc["definitions"][0]["implementation"]["logic"]["pipelines"]
        pipe = next(p for p in pipes if p["name"] == "nested")
        calls = pipe["calls"]
        assert any(not c["slots"] for c in calls)
        assert any(a["begin"] < b["begin"] < b["end"] < a["end"] for a in calls for b in calls)
        # Split a single physical line and preserve empty fragments. The offsets
        # following this prefix must shift by bytes, including both CR and LF.
        prefix = "/*中文*/\r\n"
        shift = len(prefix.encode())
        block = pipe["body"]
        block["code"] = {"lang": "vulcpp", "text": prefix + plain(block["code"])}
        block["ends"] = [0, 2, 5, 5, shift] + [end + shift for end in block["ends"]]
        for call in calls:
            for key in ("begin", "argsBegin", "end"):
                call[key] += shift
        pipe["returns"] = [r + shift for r in pipe["returns"]]
    normalized = {k: deepcopy(doc[k]) for k in ("globals", "definitions", "driver") if k in doc}
    for _, code in codes(normalized):
        code.update(lang="vulcpp", text=plain(code))

    for path, _ in codes(doc):
        kind = "/".join(key for key in path.split("/") if key and not key.isdecimal())
        if kind not in seen:
            case.change(path, {"lang": "vulcppb64", "text": "YR=="}, where=path + "/text")
            seen.add(kind)

    case.manifest.write_bytes(seal(doc))
    baseline = base.with_suffix(".baseline")
    invoke(CONSUMER, case.package, baseline)
    reference = contents(baseline)
    # Flip each tag independently so that mixed documents exercise both branches.
    # Full also forces each representation across the complete manifest.
    for mode in (["mixed"] if lite else ["plain", "base64", "mixed"]):
        changed = deepcopy(doc)
        for _, code in codes(changed):
            if mode == "base64" or (mode == "mixed" and code["lang"] == "vulcpp"):
                code.update(lang="vulcppb64", text=b64encode(plain(code).encode()).decode())
            else:
                code.update(lang="vulcpp", text=plain(code))
        case.manifest.write_bytes(seal(changed))
        dump = base.with_suffix(f".{mode}.json")
        out = base.with_suffix(f".{mode}")
        if mode == "mixed":
            copy = base.with_suffix(".copy")
            invoke(CONSUMER, case.package, out, "--dump", dump, "--resave", copy)
            assert contents(copy) == contents(case.package)
        else:
            invoke(CONSUMER, case.package, out, "--dump", dump)
        assert json.loads(dump.read_bytes()) == normalized
        if mode == "mixed":
            assert json.loads(case.manifest.read_bytes())["snapshotId"] != case.doc["snapshotId"]
        assert contents(out) == reference
    return len(list(codes(doc)))


def freeze(work, source):
    project = ROOT / source
    name = project.name
    args = []
    if name == "pipeline_callbacks":
        project = shutil.copytree(project, work / "callbacks_source")
        # Keep the real nested and statically discarded calls, and make the
        # innermost request a one-element array with a template coordinate.
        top = project / "Top.vul"
        main = project / "Main.utb"
        top.write_text(top.read_text().replace("permit, handshake=true);", "permit, handshake=true, dims=[1]);")
                       .replace("permit()", "permit<0>()"))
        main.write_text(main.read_text().replace("SERVICE(permit,", "SERVICE(permit, dims=[1],"))
    if name == "typed_fifo":
        args = ["-C", ROOT / "example-component"]
    draft = work / f"{name}.json"
    invoke(BUILD / "vulcpp2ir", "-m", project / "Main.utb", "-o", draft)
    invoke(BUILD / "vulbuild", "--ir", draft, "--backend", "sim", "--emit-static", *args, "-o", work / name)
    return Cases(work / name)


def run(work: Path, lite: bool):
    work = work.resolve()
    if not lite:
        # Keep the published schema reproducible without a Python JSON Schema dependency.
        tool = work / "schema"
        invoke(compiler(), "-std=c++20", "-Isrc", "-Ithird_party", "regression/vulir_static/schema.cpp", "-o", tool)
        assert subprocess.check_output([tool]) == (ROOT / "doc/vulir/static.schema.json").read_bytes()
    write_sample(work / "counter")
    sample = Cases(work / "counter")
    corrupt_sample(sample)
    array = freeze(work, "example/array1d")
    array.change("/instances/0/children/0/coord/0", 4, "IR_CONNECT")
    array.change("/instances/0/connections/0/to/port", "right_out", "IR_CONNECT",
                 where="/instances/0/connections/0/to")
    cdc = freeze(work, "example/cdc")
    cdc.change("/clocks/1/parent", "C1", "IR_CONNECT")
    stages = freeze(work, "example/staged_pipeline")
    path = "/execution/domains/0/actions"
    actions = stages.doc["execution"]["domains"][0]["actions"]
    stages.change(path, actions[:-1], "IR_STAGE")
    stages.change(path + "/1", actions[0], "IR_STAGE")
    callbacks = freeze(work, "regression/pipeline_callbacks")
    pipe = LOGIC + "/pipelines/0"
    for key in ("begin", "argsBegin", "end"):
        callbacks.change(pipe + "/calls/0/" + key, 2**32-1, "IR_PIPE")
    callbacks.change(pipe + "/returns/0", 2**32-1, "IR_PIPE")
    fifo = freeze(work, "example/component_v1/typed_fifo")
    assert fifo.doc["definitions"][1]["implementation"]["kind"] == "cppModel"
    cache = freeze(work, "example/map_cache")

    seen = set()
    count = sum(encodings(case, seen, lite) for case in (stages, callbacks, fifo, cache))
    if not lite:
        result = invoke(work / "pipeline_callbacks.mixed/run.sh")
        assert "PIPELINE CALLBACKS PASS" in result, result
    assert seen == {"globals/helpers/code", "definitions/scope/helpers/code",
                    "driver/globals/code", "driver/simulation/code", "driver/services/ready",
                    "driver/services/body/code"} | {
        "definitions/implementation/logic/" + suffix for suffix in (
            "objects/init/code", "objects/reset/code", "objects/hash/expr",
            "pipelines/body/code", "pipelines/calls/coordinates", "ticks/body/code",
            "services/body/code", "services/ready/code", "queries/body/code")
    }, seen
    rejected = sum(c.rejections for c in (sample, array, cdc, stages, callbacks, fifo, cache))
    print(f"S06/S07: {rejected} rejected cases, {count} code objects across {len(seen)} fields")
