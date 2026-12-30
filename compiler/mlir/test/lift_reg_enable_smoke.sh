#!/usr/bin/env bash
# Gate for pyc-lift-reg-enable: a register's hold multiplexer becomes its enable operand.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"

if [[ ! -x "${PYC_OPT}" ]]; then
  echo "fail: build pyc-opt before running this gate" >&2
  exit 1
fi

OUT="${TMPDIR:-/tmp}/lift_reg_enable_out.mlir"
"${PYC_OPT}" "${ROOT}/compiler/mlir/test/lift_reg_enable.mlir" \
  --pass-pipeline='builtin.module(func.func(pyc-lift-reg-enable))' -o "${OUT}"

grep -q 'pyc.reg %arg0, %arg1, %arg2, %1, %0 : i8' "${OUT}"
grep -q 'pyc.not %arg2 : i1' "${OUT}"
grep -c 'pyc.reg ' "${OUT}" | grep -qx '3'
grep -q 'lift_reg_enable_lifted = 2 : i64' "${OUT}"

echo "lift_reg_enable_smoke: PASS"
