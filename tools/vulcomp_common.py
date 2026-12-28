"""Shared component CLI transport, diagnostics and workspace ownership."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

BIN = Path(__file__).resolve().parent
LEVELS = ("schema", "interface", "elaboration", "compile", "behavior", "equivalence")


class Failure(Exception):
    def __init__(self, code, message, **details):
        super().__init__(message)
        self.code = code
        self.details = details


def write_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile("w", dir=path.parent, delete=False, encoding="utf-8") as stream:
        tmp = Path(stream.name)
        try:
            json.dump(value, stream, indent=2, ensure_ascii=False)
            stream.write("\n")
            stream.close()
            os.replace(tmp, path)
        finally:
            tmp.unlink(missing_ok=True)


def options(args):
    result = []
    for key in ("component", "component_lib", "trust", "param", "option", "type", "header"):
        for item in getattr(args, key):
            result.extend(["--" + key.replace("_", "-"), str(item)])
    for key in ("vendor", "family", "cache", "timeout"):
        if getattr(args, key) is not None:
            result.extend(["--" + key, str(getattr(args, key))])
    return result


def environment(args):
    env = os.environ.copy()
    env.pop("VULCOMP_FAILURE_DIR", None)
    if args.keep_on_failure:
        env["VULCOMP_FAILURE_DIR"] = str(args.work)
    return env


def core(args, action, name=None, output=None):
    cmd = [BIN / "vulcomp-core", action]
    if name or args.name:
        cmd.append(name or args.name)
    cmd += options(args)
    if args.backend:
        cmd.extend(["--backend", args.backend])
    if args.circt:
        cmd.append("--circt")
    if args.release:
        cmd.append("--release")
    if output:
        cmd.extend(["-o", output])
    result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            env=environment(args), errors="replace")
    data = _response(action, result)
    if result.stderr and not args.json:
        import sys
        print(result.stderr, file=sys.stderr, end="")
    return data


def stub_payload(action, payload):
    # Forward the original baseline verbatim, including any duplicate keys.
    if not isinstance(payload, bytes):
        payload = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    result = subprocess.run([BIN / "vulcomp-core", action], input=payload, capture_output=True)
    return _response(action, result)


def _response(action, result):
    try:
        data = json.loads(result.stdout)
    except ValueError:
        raise Failure("E_CORE", f"{action} exited {result.returncode}\n{result.stderr[-2048:]}") from None
    if result.returncode:
        raise Failure(**data["error"], stage=action)
    return data
