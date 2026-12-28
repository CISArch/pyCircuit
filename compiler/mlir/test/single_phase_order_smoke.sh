#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "${OUT}"' EXIT
export PYTHONPATH="${ROOT}/compiler/frontend${PYTHONPATH:+:${PYTHONPATH}}"

if ! command -v verilator >/dev/null 2>&1; then
  echo "single_phase_order_smoke: SKIP (verilator not found)"
  exit 0
fi

for k in acyclic cyclic; do
  d="${OUT}/${k}"
  python3 -m pycircuit.cli build "${ROOT}/compiler/mlir/test/Inputs/tb_single_phase_${k}.py" \
    --out-dir "${d}" --target both --run-verilator --jobs 8 >"${d}.log" 2>&1 || { tail -n 20 "${d}.log"; exit 1; }
  "${d}/cpp_build/build/pyc_tb" >"${d}.cpp.raw" 2>&1
  (cd "${d}" && "./verilator_build/Vtb_single_phase_${k}" >"${d}.vl.raw" 2>&1)
  for b in cpp vl; do
    grep '^\[tb\]' "${d}.${b}.raw" | sed 's/=0x/=/g' >"${d}.${b}.txt"
  done
  [[ -s "${d}.cpp.txt" ]] || { echo "fail: ${k} printed no samples" >&2; exit 1; }
  diff "${d}.cpp.txt" "${d}.vl.txt" || { echo "fail: ${k} differs between C++ and Verilator" >&2; exit 1; }
done

python3 - "${OUT}" <<'PY'
import pathlib
import re
import sys


def bodies(kind):
    top = f"single_phase_{kind}"
    src = "".join(p.read_text() for p in sorted(pathlib.Path(sys.argv[1], kind, "device", "cpp", top).glob("*.cpp")))
    out = []
    for name in ("tick_sample", "tick_commit"):
        head = f"void {top}::{name}() {{"
        start = src.index(head) + len(head)
        out.append(src[start : src.index("\n  }\n", start)])
    return out


update = re.compile(r"\.commit\(\)|tick_commit\(\)|has_pending")
sample, commit = bodies("acyclic")
if update.search(commit) or sample.count("->step();") != 2:
    raise SystemExit(f"fail: acyclic design kept a separate commit phase\n{sample}\n{commit}")
sample, commit = bodies("cyclic")
if ".commit();" not in commit or ".compute_reset(true);" not in sample or ".compute_fast(true);" not in sample:
    raise SystemExit(f"fail: cyclic design must keep sample and commit apart\n{sample}\n{commit}")
PY

echo "single_phase_order_smoke: PASS"
