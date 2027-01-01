#!/usr/bin/env bash
# Gate: pyc-fuse-comb joins single-op groups that read the same producer
# groups into one comb; larger groups and groups reading other producers stay.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"

if [[ ! -x "${PYC_OPT}" ]]; then
  echo "fail: build pyc-opt before running this gate" >&2
  exit 1
fi

INPUT="${ROOT}/compiler/mlir/test/Inputs/fuse_comb_merge_tiny.mlir"
run() { "${PYC_OPT}" "${INPUT}" "$@" 2>&1; }

count=$(run --pyc-fuse-comb=merge-tiny-ops=0 | grep -c 'pyc.comb(')
if [[ "${count}" != 7 ]]; then
  echo "fail: expected 7 combs with merge-tiny-ops=0, got ${count}" >&2
  exit 1
fi

run --pyc-fuse-comb | python3 -c '
import re, sys
ir = sys.stdin.read()
combs = re.findall(r"= pyc\.comb\(([^)]*)\)[^{]*\{(.*?)\n    \}", ir, re.S)
merged = [c for c in combs if len(re.findall(r"pyc\.mux ", c[1])) == 2]
others = [c for c in combs if c not in merged]
if len(combs) != 6 or len(merged) != 1 or len(merged[0][0].split(",")) != 4:
    raise SystemExit(f"fail: the two mux groups were not joined\n{ir}")
if any("pyc.mux " in c[1] and "pyc.and " in c[1] for c in others):
    raise SystemExit(f"fail: a larger group was joined\n{ir}")
if not any("pyc.xor %" in c[1] and len(c[0].split(",")) == 2 for c in others):
    raise SystemExit(f"fail: the group reading other producers was joined\n{ir}")
'

echo "fuse_comb_merge_tiny_smoke: PASS"