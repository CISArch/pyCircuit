#!/usr/bin/env bash
# Lazy comb bodies: the dirty-scheduler fixtures rebuilt with laziness forced
# onto every comb keep their behavior (first eval, idle, fanout and
# reconvergence, commit wake, instance outputs) while their bodies carry the
# input guards that skip unchanged cones.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"
CXX="${CXX:-c++}"
INPUTS="${ROOT}/compiler/mlir/test/Inputs"
OUT="${ROOT}/.pycircuit_out/gates/comb_lazy"

if [[ ! -x "${PYCC}" ]]; then
  echo "skip: pycc not built at ${PYCC}" >&2
  exit 0
fi
export PYTHONPATH="${ROOT}/compiler/frontend:${PYTHONPATH:-}"

rm -rf "${OUT}"
mkdir -p "${OUT}"

common=(--logic-depth=256 --build-profile=dev-fast --inline-policy=off
        --hierarchy-policy=strict --cpp-comb-lazy-min-results=1
        --cpp-comb-lazy-min-leaves=0)

# <name> <design> <driver>: the driver includes "<name>.cpp".
check() {
  local dir="${OUT}/$1"
  mkdir -p "${dir}"
  if [[ "$2" == *.py ]]; then
    python3 -m pycircuit.cli emit "$2" -o "${dir}/$1.pyc"
    local design="${dir}/$1.pyc"
  else
    local design="$2"
  fi
  "${PYCC}" "${design}" --emit=cpp -o "${dir}/$1.cpp" "${common[@]}"
  grep -q '_pyc_comb_dirty.clearWordUnchecked' "${dir}/$1.cpp"
  "${CXX}" -std=c++17 -O0 -I"${dir}" \
    -I"${ROOT}/.pycircuit_out/toolchain/install/include" \
    "$3" -o "${OUT}/run_$1"
  "${OUT}/run_$1"
}

check comb_dirty_scheduler "${INPUTS}/comb_dirty_scheduler.mlir" \
  "${INPUTS}/comb_dirty_scheduler_driver.cpp"
check comb_dirty_state "${INPUTS}/comb_dirty_state.py" \
  "${INPUTS}/comb_dirty_state_driver.cpp"
check comb_dirty_instance "${INPUTS}/comb_dirty_instance.py" \
  "${INPUTS}/comb_dirty_instance_driver.cpp"

echo "comb_lazy_smoke: PASS"
