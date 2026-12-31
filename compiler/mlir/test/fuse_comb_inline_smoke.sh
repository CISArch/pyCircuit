#!/usr/bin/env bash
# Gate: GSIM-style node inline/extract cost model in fuse-comb.  Shared small
# nodes inline into their consumer groups when recomputation is cheaper than a
# separate comb plus its publish/dispatch cost; wide cones stay extracted.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"
CXX="${CXX:-c++}"
FIXTURE="${ROOT}/compiler/mlir/test/Inputs/fuse_comb_inline.mlir"
DRIVER="${ROOT}/compiler/mlir/test/Inputs/fuse_comb_inline_driver.cpp"
OUT="${ROOT}/.pycircuit_out/gates/fuse_comb_inline"

if [[ ! -x "${PYC_OPT}" || ! -x "${PYCC}" ]]; then
  echo "fail: build pycc/pyc-opt before running this gate" >&2
  exit 1
fi

check_ir() {
  local mode="$1" expect_combs="$2" expect_ands="$3" expect_muls="$4"
  "${PYC_OPT}" "${FIXTURE}" "--pyc-fuse-comb${mode}" | python3 -c '
import re, sys
ir = sys.stdin.read()
combs = re.findall(r"= pyc\.comb\(([^)]*)\)(.*?)\n    \}", ir, re.S)
ands = len(re.findall(r"pyc\.and ", ir))
muls = len(re.findall(r"pyc\.mul ", ir))
want_combs, want_ands, want_muls = (int(x) for x in sys.argv[1:4])
mux_combs = [b for _, b in combs if "pyc.mux" in b]
mul_combs = [b for _, b in combs if "pyc.mul" in b]
ok = (len(combs) == want_combs and ands == want_ands and muls == want_muls)
if want_combs == 4:
    # Extracted wide cone stays its own comb; the small %x cone is copied
    # into both consumer combs before their mux.
    ok = ok and len(mux_combs) == 2 and len(mul_combs) == 1
    ok = ok and all("pyc.and" in b for b in mux_combs)
    ok = ok and "pyc.and" not in mul_combs[0] and "pyc.mux" not in mul_combs[0]
if want_combs == 3:
    # Both shared cones inline: the latch plus two consumer combs remain.
    ok = ok and len(mux_combs) == 2 and len(mul_combs) == 2
    ok = ok and all("pyc.and" in b and "pyc.mul" in b for b in mux_combs)
if not ok:
    raise SystemExit(f"fail: unexpected fuse-comb inline shape\n{ir}")
' "${expect_combs}" "${expect_ands}" "${expect_muls}"
}

# Default path keeps the baseline partition: %x and the wide cone extracted.
check_ir "" 5 1 1
# Cost model inlines the one-op shared %x cone (K=2) and extracts the wide one.
check_ir "=inline=cost" 4 2 1
# Node-cost override 1 forces extraction everywhere; 256 forces inlining too.
check_ir "=inline=cost node-cost=1" 5 1 1
check_ir "=inline=cost node-cost=256" 3 2 2

rm -rf "${OUT}"
mkdir -p "${OUT}"
COMMON=(--logic-depth=256 --build-profile=dev-fast --inline-policy=off --hierarchy-policy=strict)

run_case() {
  local name="$1"; shift
  local dir="${OUT}/${name}"
  mkdir -p "${dir}"
  "${PYCC}" "${FIXTURE}" --emit=cpp -o "${dir}/fuse_comb_inline.cpp" "${COMMON[@]}" "$@"
  "${CXX}" -std=c++17 -O0 -I"${dir}" -I"${ROOT}/.pycircuit_out/toolchain/install/include" \
    "${DRIVER}" -o "${OUT}/run_${name}"
  "${OUT}/run_${name}"
}

run_case baseline
run_case cost --fuse-comb-inline=cost
run_case extract --fuse-comb-inline=cost --fuse-comb-node-cost=1
run_case inline_all --fuse-comb-inline=cost --fuse-comb-node-cost=64

echo "fuse_comb_inline_smoke: PASS"
