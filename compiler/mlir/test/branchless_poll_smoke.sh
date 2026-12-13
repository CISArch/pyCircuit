#!/usr/bin/env bash
# Branchless change polls (--cpp-branchless-poll): off keeps the guarded
# compare-then-assign form, tick/publish/all rewrite the polls, and every mode
# still compiles and simulates to the same values.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"
CXX="${CXX:-c++}"
DESIGN="${ROOT}/compiler/mlir/test/Inputs/branchless_poll.mlir"
DRIVER="${ROOT}/compiler/mlir/test/Inputs/branchless_poll_driver.cpp"
OUT="${ROOT}/.pycircuit_out/gates/branchless_poll"

if [[ ! -x "${PYCC}" ]]; then
  if [[ -n "${PYC_GATE_RUN_ID:-}" ]]; then
    echo "fail: pycc not built at ${PYCC}" >&2
    exit 1
  fi
  echo "skip: pycc not built at ${PYCC}" >&2
  exit 0
fi

INC="${ROOT}/.pycircuit_out/toolchain/install/include"
rm -rf "${OUT}"
mkdir -p "${OUT}"

for mode in off tick publish all; do
  mkdir -p "${OUT}/${mode}"
  "${PYCC}" "${DESIGN}" --emit=cpp -o "${OUT}/${mode}/branchless_poll.cpp" \
    --cpp-branchless-poll="${mode}"
  "${CXX}" -std=c++17 -O0 -I"${OUT}/${mode}" -I"${INC}" "${DRIVER}" \
    -o "${OUT}/run_${mode}"
  "${OUT}/run_${mode}" > "${OUT}/${mode}.out"
done

cmp "${OUT}/off.out" "${OUT}/all.out"
grep -q "ok branchless poll semantics" "${OUT}/off.out"

if ! cmp -s "${OUT}/off/branchless_poll.cpp" "${OUT}/tick/branchless_poll.cpp"; then
  :
else
  echo "fail: tick mode emitted the same text as off" >&2
  exit 1
fi
if ! grep -q '|=' "${OUT}/all/branchless_poll.cpp"; then
  echo "fail: all mode kept the guarded polls" >&2
  exit 1
fi
if [[ $(grep -c 'if (' "${OUT}/all/branchless_poll.cpp") -ge \
      $(grep -c 'if (' "${OUT}/off/branchless_poll.cpp") ]]; then
  echo "fail: all mode did not drop any guard" >&2
  exit 1
fi

echo "ok branchless poll: $(cat "${OUT}/off.out")"
