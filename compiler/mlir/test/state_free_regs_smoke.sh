#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"

if [[ ! -x "${PYC_OPT}" ]]; then
  echo "fail: build pyc-opt before running this gate" >&2
  exit 1
fi

OUT="${TMPDIR:-/tmp}/state_free_regs_out.mlir"
"${PYC_OPT}" "${ROOT}/compiler/mlir/test/state_free_regs.mlir" \
  --pass-pipeline='builtin.module(func.func(pyc-mark-state-free-regs))' -o "${OUT}"

grep -q 'pyc.state_free} : i8' "${OUT}"
[[ "$(grep -c 'pyc.state_free' "${OUT}")" == "3" ]]
grep -q 'state_free_regs = 3 : i64' "${OUT}"
grep -q '%9 = pyc.reg %arg0, %arg1, %8, %0 {pyc.state_free}' "${OUT}"
grep '%6 = pyc.reg %arg0, %arg1, %5, %0 {pyc.state_free}' "${OUT}"
grep '%2 = pyc.reg %arg0, %arg1, %1, %0 {pyc.state_free}' "${OUT}"
if grep -q '%4 = pyc.reg %arg0, %arg1, %3, %0 {pyc.state_free}' "${OUT}"; then exit 1; fi

echo "state_free_regs_smoke: PASS"
