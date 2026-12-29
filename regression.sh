#!/usr/bin/env bash
# 开发中每次修改运行 lite，每个版本提交前运行 full。详见 regression/README.md。
(
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: bash regression.sh [lite|full] [--no-circt]
  lite, --lite  Default. Check all projects and generator paths after each change.
  full, --full  Run all syntax, integration and long cycle checks before each version commit.
  --no-circt    Skip CIRCT in both Python checks and simulations.
VUL_REGRESSION_JOBS limits build and test jobs (positive integer, default 4).
VUL_CXX specifies the Clang++ 18 executable (default clang++-18).
Only one regression group may run per checkout, including RTLzz.
See regression/README.md for coverage and logs.
EOF
}

level=
run_circt=1
for option in "$@"; do
    case "$option" in
        lite|--lite|full|--full)
            if [[ -n "$level" ]]; then
                echo "[regression] Select only one level: lite or full." >&2
                exit 2
            fi
            level="${option#--}" ;;
        --no-circt) run_circt=0 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "[regression] Unknown option: $option" >&2; usage >&2; exit 2 ;;
    esac
done
level=${level:-lite}
export VUL_REGRESSION_LEVEL="$level" VUL_REGRESSION_CIRCT="$run_circt"

# Keep explicit relative paths valid in generated projects and temporary directories.
if [[ ${VUL_CXX:-} == */* && $VUL_CXX != /* ]]; then
    export VUL_CXX="$PWD/$VUL_CXX"
fi
cd "$(dirname "${BASH_SOURCE[0]}")"
backends=(sim rtl)
if (( run_circt )); then
    if ! command -v circt-opt >/dev/null 2>&1; then
        echo "[regression] circt-opt not found in PATH. See README.md or use --no-circt." >&2
        exit 1
    fi
    backends+=(circt)
fi

# Both levels discover the same projects and standalone tests.
for file in regression/smoke_paths.py regression/smoke/Main.utb; do
    if [[ ! -f "$file" ]]; then
        echo "[regression] Missing smoke test: $file" >&2
        exit 1
    fi
done
python_files=(regression/*.py)
main_files=(regression/*/Main.utb)
echo "[regression] Level: $level | backends: ${backends[*]} | Python: ${#python_files[@]} | projects: ${#main_files[@]}"
exec python3 regression/tools/lite.py --build "${python_files[@]}" "${main_files[@]}"
)
