#!/usr/bin/env bash
# 开发中每次修改运行 lite，每个版本提交前运行 full。详见 regression/README.md。
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: bash regression.sh [lite|full] [--no-circt]
  lite, --lite  Default. Check all projects and generator paths after each change.
  full, --full  Run all syntax, integration and long cycle checks before each version commit.
  --no-circt    Skip CIRCT in both Python checks and simulations.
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
cmake -S . -B build
cmake --build build --parallel

if [[ "$level" == lite || -n "${VUL_REGRESSION_JOBS:-}" ]]; then
    status=0
    python3 regression/tools/lite.py "${python_files[@]}" "${main_files[@]}" || status=$?
    if [[ "${BASH_SOURCE[0]}" != "$0" ]]; then return "$status"; fi
    exit "$status"
fi

summaries=()
passed=0
failed=0
record_result() {
    local name=$1 status=$2
    if (( status == 0 )); then
        summaries+=("PASS $name")
        passed=$((passed + 1))
    else
        summaries+=("FAIL $name")
        failed=$((failed + 1))
    fi
}

for file in "${python_files[@]}"; do
    name=${file##*/}
    echo "[regression] === $name ==="
    status=0
    options=()
    if [[ "$name" == generator_components_v1.py ]]; then
        options+=(--report build/components-full.json)
    fi
    python3 "$file" "${options[@]}" || status=$?
    record_result "$name (exit=$status)" "$status"
done

run_backend() {
    local main=$1 backend=$2 out=$3
    local -a generator
    case "$backend" in
        sim) generator=(build/vulsimgen) ;;
        rtl) generator=(build/vulrtlgen) ;;
        circt) generator=(build/vulrtlgen --circt) ;;
    esac
    "${generator[@]}" -m "$main" -f -o "$out" || return $?
    "$out/run.sh"
}

for main in "${main_files[@]}"; do
    dir=${main%/*}
    name=${dir##*/}
    echo "[regression] === $name ==="
    # Backends have separate output trees. Keep each log outside its generator's -f directory.
    pids=()
    for backend in "${backends[@]}"; do
        out="build/$name-$backend"
        run_backend "$main" "$backend" "$out" >"$out.log" 2>&1 &
        pids+=("$!")
    done
    failed_project=0
    results=()
    for i in "${!backends[@]}"; do
        backend=${backends[i]}
        log="build/$name-$backend.log"
        status=0
        wait "${pids[i]}" || status=$?
        results+=("$backend=$status")
        echo "[regression] $name $backend exit=$status ($log)"
        if (( status != 0 )); then
            failed_project=1
            tail -n 30 "$log" >&2
        fi
    done
    record_result "$name (${results[*]})" "$failed_project"
done

echo "[regression] Results: $passed passed, $failed failed ($level)"
printf '[regression] %s\n' "${summaries[@]}"
(( failed == 0 ))
