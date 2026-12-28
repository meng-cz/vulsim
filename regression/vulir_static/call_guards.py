"""Build fail-fast --wrap counters for cross-object calls from the static consumer."""
from pathlib import Path
import subprocess
import sys

# Resolve every overload from the actual archives, independently of the C++ ABI.
GUARDS = (
    "vulir::decodeDraft", "vulir::Project::analyze", "vulir::elaborate", "vulir::analyzeSnapshot",
    "vulcomponent::BuildSession::elaborate", "vulcomponent::BuildSession::resolve",
    "vulcomponent::Imports::load", "vulcomponent::Generators::describe",
    "vulcomponent::Generators::generate", "vulcomponent::Generators::run",
    "vulir::bindTopArguments", "vulir::bindModule", "materializeLocalConnections",
    "materializeConcreteConnections", "vulmodule::detail::lowerStagedPipelines",
    "vulmodule::detail::lowerStagedInterfaces", "bindAsyncQueues", "planClocks",
    "vulmodule::scheduling::scheduleActions", "vulmodule::scheduling::analyzeCalls",
    "vulmodule::scheduling::sortUpdates",
)


def main(nm, cpp, response, *archives):
    raw = subprocess.check_output([nm, "-g", "--defined-only", *archives], text=True)
    symbols = [line.split()[-1] for line in raw.splitlines() if " T " in line]
    demangled = subprocess.check_output(["c++filt"], input="\n".join(symbols) + "\n", text=True)
    pairs = [(symbol, full.partition("(")[0]) for symbol, full in zip(symbols, demangled.splitlines(), strict=True)]
    matched = [(symbol, name) for symbol, name in pairs if name in GUARDS]
    missing = set(GUARDS) - {name for _, name in matched}
    if missing:
        raise ValueError(f"missing call guards: {sorted(missing)}")
    Path(response).write_text("".join(f"--wrap={symbol}\n" for symbol, _ in matched))
    with Path(cpp).open("w") as out:
        out.write('#include <iostream>\n#include <stdexcept>\n')
        out.write('static unsigned calls = 0;\n')
        for symbol, name in matched:
            out.write(f'extern "C" [[noreturn]] void __wrap_{symbol}() {{ '
                      f'++calls; throw std::runtime_error("forbidden call: {name}"); }}\n')
        out.write(f'void checkStaticCalls() {{ std::cout << "guards={len(matched)} forbidden_calls=" << calls << "\\n"; }}\n')


if __name__ == "__main__":
    main(*sys.argv[1:])
