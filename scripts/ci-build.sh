#!/usr/bin/env bash
set -euo pipefail
preset=${1:?CMake preset is required}
case "$preset" in icx-release|gcc-release) ;; *) echo "Unsupported CI preset: $preset" >&2; exit 2 ;; esac
: "${LAPLACE_BUILD:?}" "${LAPLACE_OPERATIONS:?}"
tsv=$LAPLACE_OPERATIONS/dependencies.tsv
mkdir -p "$LAPLACE_BUILD/deps-src"
for name in eigen spectra; do
  row=$(awk -F'\t' -v n="$name" '$1 == n && $7 == "headers"' "$tsv")
  [ -n "$row" ] || { echo "$name: missing from the dependency manifest" >&2; exit 1; }
  origin=$(echo "$row" | cut -f4); pin=$(echo "$row" | cut -f6); dir=$LAPLACE_BUILD/deps-src/$name
  [ -d "$dir/.git" ] || git clone -q --filter=blob:none --no-checkout "$origin" "$dir"
  git -C "$dir" fetch -q origin "$pin"
  git -C "$dir" -c advice.detachedHead=false checkout -q "$pin"
  test "$(git -C "$dir" rev-parse HEAD)" = "$pin"
  export "LAPLACE_$(echo "$name" | tr a-z A-Z)_DIR=$dir"
done
if [[ "$preset" = icx-* ]]; then
  # Intel's environment script uses unset optional variables.
  set +u
  . /opt/intel/oneapi/setvars.sh >/dev/null 2>&1
  set -u
fi
export OMP_NUM_THREADS=${OMP_NUM_THREADS:-$(nproc)} MKL_NUM_THREADS=${MKL_NUM_THREADS:-$(nproc)}
: "${LAPLACE_TIER0:?The verification job must select its prepared inputs}"
prepared=$(bash "$(dirname "$0")/ci-prepared-inputs.sh")
export LAPLACE_TIER0="$prepared/tier0.bin" LAPLACE_FLAGS="$prepared/tier0.flags" LAPLACE_HIGHWAY="$prepared/tier0.highway"
cmake --preset "$preset" -DLAPLACE_TIER0="$LAPLACE_TIER0" -DLAPLACE_EIGEN_DIR="$LAPLACE_EIGEN_DIR" -DLAPLACE_SPECTRA_DIR="$LAPLACE_SPECTRA_DIR"
cmake --build --preset "$preset"
if [[ "$preset" = icx-release ]]; then
  # CTest otherwise succeeds when dotnet or the ABI target was missing at configure time.
  CC=icx node tools/csharp/generate.mjs --check
  ctest --test-dir "$LAPLACE_BUILD/Laplace-Native/$preset" --show-only=json-v1 |
    python3 -c 'import json,sys
if not any(test["name"] == "csharp_abi" for test in json.load(sys.stdin)["tests"]):
    sys.exit("icx-release did not register the csharp_abi test")'
fi
