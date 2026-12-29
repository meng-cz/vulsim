"""C++ compiler selection for tests and Verilator builds."""
import os
import shutil


def compiler_env(**overrides: str) -> dict[str, str]:
    """Keep an explicit relative driver path valid in a child with a different cwd."""
    env = dict(os.environ, **overrides)
    name = env.get("VUL_CXX", "")
    if os.path.dirname(name) and not os.path.isabs(name):
        env["VUL_CXX"] = os.path.abspath(name)
    return env


def compiler() -> str:
    """Resolve one executable before changing directory. Keep the C++ driver name."""
    name = os.environ.get("VUL_CXX") or "clang++-18"
    path = shutil.which(name)
    if not path:
        raise FileNotFoundError(f"C++ compiler {name!r} not found or not executable (VUL_CXX)")
    return os.path.abspath(path)


def verilator_env() -> dict[str, str]:
    # verilated.mk sets both variables. Override them as make arguments, leaving
    # a quoted shell variable after MAKEFLAGS parsing and recipe expansion.
    flags = 'CXX="$$$$VUL_CXX" LINK="$$$$VUL_CXX" CFG_CXXFLAGS_COROUTINES=-std=c++20'
    return dict(os.environ, VUL_CXX=compiler(),
                MAKEFLAGS=(os.environ.get("MAKEFLAGS", "") + " " + flags).strip())
