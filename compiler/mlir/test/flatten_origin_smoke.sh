#!/usr/bin/env bash
# Gate for flatten/state-loop co-existence: state ops keep the originating
# module, loop grouping stays per module, and flattening does not change the
# simulated cycle count of the hierarchical fixture.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
TEST="${ROOT}/compiler/mlir/test"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"

if [[ ! -x "${PYC_OPT}" || ! -x "${PYCC}" ]]; then
  echo "fail: build pyc-opt and pycc before running this gate" >&2
  exit 1
fi

if [[ -n "${FILECHECK:-}" ]]; then
  FILECHECK_BIN="${FILECHECK}"
elif command -v FileCheck >/dev/null 2>&1; then
  FILECHECK_BIN="$(command -v FileCheck)"
else
  FILECHECK_BIN="$(ls -1v /usr/lib/llvm-*/bin/FileCheck /usr/local/opt/llvm/bin/FileCheck /opt/homebrew/opt/llvm/bin/FileCheck 2>/dev/null | tail -1)" || true
fi
if [[ -z "${FILECHECK_BIN}" || ! -x "${FILECHECK_BIN}" ]]; then
  echo "fail: FileCheck not found (install any llvm package or set FILECHECK)" >&2
  exit 1
fi

TMP_DIR="$(mktemp -d /tmp/pyc-flatten-origin.XXXXXX)"
trap 'rm -rf "${TMP_DIR}"' EXIT

"${PYC_OPT}" "${TEST}/flatten_origin_models.mlir" \
  --pass-pipeline='builtin.module(pyc-flatten-instances)' \
  -o "${TMP_DIR}/flatten.mlir"
"${FILECHECK_BIN}" "${TEST}/flatten_origin_models.mlir" \
  --check-prefix=FLAT --input-file="${TMP_DIR}/flatten.mlir"

"${PYC_OPT}" "${TEST}/flatten_origin_models.mlir" \
  --pass-pipeline='builtin.module(pyc-flatten-instances,pyc-check-flatten-origin,func.func(pyc-state-loop-partition))' \
  -o "${TMP_DIR}/partition.mlir"
"${FILECHECK_BIN}" "${TEST}/flatten_origin_models.mlir" \
  --check-prefix=LOOP --input-file="${TMP_DIR}/partition.mlir"

"${PYC_OPT}" "${TEST}/Inputs/flatten_origin_missing.mlir" \
  --pass-pipeline='builtin.module(pyc-check-flatten-origin)' \
  --verify-diagnostics -o /dev/null

python3 "${TEST}/check_flatten_origin_models.py" \
  --pycc "${PYCC}" --cxx "${CXX:-c++}"

echo "flatten_origin_smoke: PASS"
