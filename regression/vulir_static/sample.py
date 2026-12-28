"""Recreate the VULIR-Static 1 Counter fixture from the ten daecaa3 inputs."""

import argparse
from hashlib import sha256
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SAMPLE_ID = "6b45927273fb2494a5d90d8ac0a8e4db2e99b30599ab516c14002235a33c3dd5"
INPUTS = (
    "config/pipeline-delays.json",
    "vullib/collections/idpool.sv",
    "vullib/collections/linkedlist.sv",
    "vullib/collections/map.sv",
    "vullib/common.h",
    "vullib/fixint.hpp",
    "vullib/memory/ram_generic.sv",
    "vullib/queues/asyncqueue.sv",
    "vullib/queues/priorityqueue.sv",
    "vullib/queues/queue.sv",
)


def canonical(value: dict) -> bytes:
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode()


def empty_scope() -> dict:
    return {"constants": {}, "types": [], "helpers": {"code": {"lang": "vulcpp", "text": ""}, "ends": []}}


def write_sample(directory: Path) -> dict:
    blobs = {}
    files = []
    for path in INPUTS:
        content = (ROOT / path).read_bytes()
        digest = sha256(content).hexdigest()
        blobs[digest] = content
        files.append({"path": path, "role": "timing" if path.startswith("config/") else "runtime",
                      "size": str(len(content)), "digest": digest, "executable": False})
    doc = {
        "format": "VULIR-Static", "version": 1,
        "target": {
            "route": "rtl", "vendor": "generic", "family": "generic", "release": True,
            "rootPath": "top", "journal": False, "dialect": "vulcpp-0.1", "emitterABI": 1,
            "llvm": "18.1.3", "rtlzzABI": 1,
        },
        "top": "I0", "globals": empty_scope(),
        "types": [{"kind": "int", "name": "Int<13>", "bits": 13, "signed": False}],
        "definitions": [{
            "module": "Counter",
            "bindings": [{"name": "WIDTH", "role": "parameter", "value": {"kind": "int", "value": "13"}}],
            "scope": empty_scope(), "connectionConfig": {"WIDTH": "13"},
            "ports": [{"kind": "query", "name": "readValue", "result": "T0", "debug": False}],
            "childSlots": [],
            "implementation": {
                "kind": "native",
                "logic": {
                    "headers": [], "objects": [], "services": [],
                    "queries": [{"port": "readValue", "body": {
                        "code": {"lang": "vulcppb64", "text": "cmV0dXJuIDE7Cg=="}, "ends": [10],
                    }}],
                    "ticks": [], "pipelines": [],
                },
            },
        }],
        "instances": [{
            "definition": "D0", "clock": "C0", "clockDiv": 1, "clockPhase": 0, "clockWires": [],
            "children": [], "connections": [], "aliases": [], "asyncPorts": [], "asyncRoutes": [],
            "queueClocks": [], "assets": {}, "variant": 0,
        }],
        "clocks": [{"kind": "source", "name": "root", "inputBit": 0}],
        "execution": {"domains": [{"clock": "C0", "root": "I0", "mode": "hardware"}], "logicOrder": []},
        "inputs": {"runtime": [f"F{i}" for i in range(1, len(files))], "timing": "F0", "units": []},
        "files": files,
    }
    doc["snapshotId"] = sha256(canonical(doc)).hexdigest()
    if doc["snapshotId"] != SAMPLE_ID:
        raise ValueError(f"Counter fixture changed ({doc['snapshotId']}). Check the daecaa3 input bytes.")
    directory.mkdir(parents=True, exist_ok=True)
    if any(directory.iterdir()):
        raise FileExistsError(f"Expected an empty output directory: {directory}")
    (directory / "blobs").mkdir()
    for digest, content in blobs.items():
        (directory / "blobs" / digest).write_bytes(content)
    (directory / "static.json").write_bytes(canonical(doc))
    return doc


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="new or empty snapshot directory")
    print(write_sample(parser.parse_args().directory)["snapshotId"])
