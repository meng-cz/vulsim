"""Resolve the exact overloaded production entry points for the publication probe."""
from pathlib import Path
import subprocess
import sys


def generate(nm, header, response, *archives):
    names = {
        "ANALYZE": "vulir::Project::analyze(vulir::BuildOptions const&)",
        "RECORDS": "vulir::statics::captureRecords(",
        "READBACK": "vulir::loadStatic(",
        "SIM": "vulir::emitSim(VulEmissionProject const&",
        "RTL": "vulir::emitRtl(VulEmissionProject const&",
    }
    raw = subprocess.check_output([nm, "-g", "--defined-only", *archives], text=True)
    symbols = [line.split()[-1] for line in raw.splitlines() if " T " in line]
    pretty = subprocess.check_output(["c++filt"], input="\n".join(symbols) + "\n", text=True)
    pairs = list(zip(symbols, pretty.splitlines(), strict=True))
    resolved = {}
    for key, prefix in names.items():
        matches = [symbol for symbol, signature in pairs if signature.startswith(prefix)]
        if len(matches) != 1:
            raise ValueError(f"expected one definition of {prefix}, found {matches}")
        resolved[key] = matches[0]
    Path(header).write_text("".join(f'#define SYMBOL_{k} "{v}"\n' for k, v in resolved.items()))
    Path(response).write_text("".join(f"--wrap={symbol}\n" for symbol in resolved.values()))


if __name__ == "__main__":
    generate(*sys.argv[1:])
