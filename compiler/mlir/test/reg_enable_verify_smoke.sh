#!/usr/bin/env bash
# Gate for the optional pyc.reg enable operand (both accepted spellings, expected-error fixtures).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"

if [[ ! -x "${PYC_OPT}" ]]; then
  echo "fail: build pyc-opt before running this gate" >&2
  exit 1
fi

for verify_case in reg_enable_verify reg_enable_bad_en_type reg_enable_missing_init \
                   reg_enable_too_many_operands; do
  "${PYC_OPT}" "${ROOT}/compiler/mlir/test/${verify_case}.mlir" \
    --verify-diagnostics -o /dev/null
done

"${PYC_OPT}" "${ROOT}/compiler/mlir/test/reg_enable_verify.mlir" -o "${TMPDIR:-/tmp}/reg_enable_roundtrip.mlir"
grep -q 'pyc.reg %arg0, %arg1, %arg2, %0 : i8' "${TMPDIR:-/tmp}/reg_enable_roundtrip.mlir"
grep -q 'pyc.reg %arg0, %arg1, %arg3, %arg2, %0 : i8' "${TMPDIR:-/tmp}/reg_enable_roundtrip.mlir"
grep -q 'pyc.reg %arg0, %arg1, %arg3, %arg2, %0 : i1' "${TMPDIR:-/tmp}/reg_enable_roundtrip.mlir"

echo "reg_enable_verify_smoke: PASS"
