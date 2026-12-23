#!/usr/bin/env bash
# Gate: ESSENT acyclic partitioning in pyc-fuse-comb: MFFC grouping,
# cutoff-controlled merges, topological order, and pycc CLI wiring.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYC_OPT="${PYC_OPT:-${ROOT}/.pycircuit_out/toolchain/build/bin/pyc-opt}"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"
CXX="${CXX:-c++}"
TEST="${ROOT}/compiler/mlir/test"
INPUT="${TEST}/Inputs/fuse_comb_essent.mlir"
OUT="${ROOT}/.pycircuit_out/gates/fuse_comb_essent"

if [[ ! -x "${PYC_OPT}" ]]; then
  echo "fail: build pyc-opt before running this gate" >&2
  exit 1
fi

rm -rf "${OUT}"
mkdir -p "${OUT}"

run_opt() {
  local input="$1" out="$2" opts="${3:-}"
  if [[ -z "${opts}" ]]; then
    "${PYC_OPT}" "${input}" --pyc-fuse-comb > "${out}"
  else
    "${PYC_OPT}" "${input}" --pyc-fuse-comb="${opts}" > "${out}"
  fi
}

run_opt "${INPUT}" "${OUT}/sig.mlir"
run_opt "${INPUT}" "${OUT}/ess.mlir" "partition-mode=essent"
run_opt "${INPUT}" "${OUT}/ess2.mlir" "partition-mode=essent small-part-cutoff=2"
run_opt "${INPUT}" "${OUT}/ess3.mlir" "partition-mode=essent small-part-cutoff=3"
run_opt "${TEST}/Inputs/fuse_comb_split.mlir" "${OUT}/split_sig.mlir"
run_opt "${TEST}/Inputs/fuse_comb_split.mlir" "${OUT}/split_ess.mlir" "partition-mode=essent"
run_opt "${TEST}/Inputs/fuse_comb_split.mlir" "${OUT}/split_ess1.mlir" "partition-mode=essent small-part-cutoff=1"
run_opt "${TEST}/Inputs/fuse_comb_wire_in_run.mlir" "${OUT}/wire_sig.mlir"
run_opt "${TEST}/Inputs/fuse_comb_wire_in_run.mlir" "${OUT}/wire_ess.mlir" "partition-mode=essent"
run_opt "${TEST}/Inputs/fuse_comb_observe.mlir" "${OUT}/observe_sig.mlir"
run_opt "${TEST}/Inputs/fuse_comb_observe.mlir" "${OUT}/observe_ess.mlir" "partition-mode=essent"
"${PYC_OPT}" "${OUT}/ess2.mlir" >/dev/null

python3 - "${OUT}" <<'PY'
import re
import sys
from collections import Counter
from pathlib import Path

out = Path(sys.argv[1])


def combs(path):
    ir = path.read_text()
    bodies = re.findall(r"= pyc\.comb\(([^)]*)\)[^{]*\{(.*?)\n    \}", ir, re.S)
    ops = []
    for args, body in bodies:
        names = re.findall(r"%\d+ = pyc\.(\w+)", body)
        ops.append((args.strip(), Counter(names)))
    return ops


def expect(cond, msg):
    if not cond:
        raise SystemExit(f"fail: {msg}")


def ops_total(parts):
    total = Counter()
    for _, body in parts:
        total.update(body)
    return total


full = Counter({"not": 4, "and": 2, "or": 2})

sig = combs(out / "sig.mlir")
expect(len(sig) == 2 and ops_total(sig) == full and sig[0][1] == Counter(),
       "signature run must fuse the two cones into one comb behind the latch")
ess = combs(out / "ess.mlir")
expect(len(ess) == 2 and ops_total(ess) == full,
       "essent default cutoff must merge the small sibling partitions")
ess2 = combs(out / "ess2.mlir")
expect(len(ess2) == 3 and ops_total(ess2) == full,
       "essent cutoff=2 must keep the two MFFC cones as separate combs")
expect(ess2[0][1] == Counter() and ess2[1][1] == ess2[2][1] == Counter({"not": 2, "and": 1, "or": 1}),
       "each MFFC cone must hold four ops in its own comb")
expect(all(args.startswith("%0#") for args, _ in ess2[1:]),
       "partitioned combs must read only the latch comb inputs")
ess3 = combs(out / "ess3.mlir")
expect(len(ess3) == 2, "essent cutoff=3 must merge same-input small siblings")

split_sig = combs(out / "split_sig.mlir")
split_ess = combs(out / "split_ess.mlir")
split_ess1 = combs(out / "split_ess1.mlir")
expect(len(split_sig) == 3 and len(split_ess) == 2 and len(split_ess1) == 3,
       "split fixture must show sibling merge only under the default cutoff")

wire_sig = combs(out / "wire_sig.mlir")
wire_ess = combs(out / "wire_ess.mlir")
expect(len(wire_sig) == 3 and len(wire_ess) == 3
       and ops_total(wire_ess) == Counter({"not": 4}),
       "essent must cut at a wire read and keep all four nots")
expect(wire_ess[-1][0] == "%0", "wire reader must stay a separate comb on the wire")

obs_sig = combs(out / "observe_sig.mlir")
obs_ess = combs(out / "observe_ess.mlir")
for label, obs in (("signature", obs_sig), ("essent", obs_ess)):
    expect(len(obs) == 2 and ops_total(obs) == Counter({"and": 1, "not": 3}),
           f"{label} observe run must fuse all ops into one comb")
observe_ir = (out / "observe_ess.mlir").read_text()
expect("pyc.alias" in observe_ir and observe_ir.count("pyc.alias") == 2
       and '"fwd"' in observe_ir and '"mid"' in observe_ir,
       "essent observe aliases must survive as leaf aliases")
PY

if "${PYC_OPT}" "${INPUT}" --pyc-fuse-comb="partition-mode=bogus" \
    >"${OUT}/bad.out" 2>"${OUT}/bad.err"; then
  echo "fail: invalid partition-mode was accepted" >&2
  exit 1
fi
grep -q "invalid pyc-fuse-comb partition-mode 'bogus'" "${OUT}/bad.err"

if [[ -x "${PYCC}" ]]; then
  INC="${ROOT}/.pycircuit_out/toolchain/install/include"
  "${PYCC}" "${INPUT}" --emit=cpp -o "${OUT}/sig.cpp" >/dev/null
  "${PYCC}" "${INPUT}" --emit=cpp --fuse-comb-partition=signature \
    -o "${OUT}/sig_explicit.cpp" >/dev/null
  cmp "${OUT}/sig.cpp" "${OUT}/sig_explicit.cpp"
  "${PYCC}" "${INPUT}" --emit=cpp --fuse-comb-partition=essent \
    --fuse-comb-cutoff=2 -o "${OUT}/ess.cpp" >/dev/null
  [[ "$(grep -c 'inline void eval_comb_[0-9]*()' "${OUT}/sig.cpp")" -eq 2 ]]
  [[ "$(grep -c 'inline void eval_comb_[0-9]*()' "${OUT}/ess.cpp")" -eq 3 ]]
  if "${PYCC}" "${INPUT}" --emit=cpp --fuse-comb-partition=bogus \
      -o "${OUT}/bad.cpp" >"${OUT}/pycc_bad.out" 2>"${OUT}/pycc_bad.err"; then
    echo "fail: pycc accepted invalid --fuse-comb-partition" >&2
    exit 1
  fi
  grep -q "invalid pyc-fuse-comb partition-mode 'bogus'" "${OUT}/pycc_bad.err"

  for model in sig ess; do
    cat > "${OUT}/driver_${model}.cpp" <<EOF
#include "${model}.cpp"
int main() {
  pyc::gen::Essent dut;
  for (int a = 0; a < 2; ++a) {
    for (int b = 0; b < 2; ++b) {
      dut.a = pyc::cpp::Wire<1>(a ? 1u : 0u);
      dut.b = pyc::cpp::Wire<1>(b ? 1u : 0u);
      dut.eval();
      int x0 = !a, x1 = x0 & b, x2 = x1 | a, x3 = !x2;
      int y0 = !b, y1 = y0 | a, y2 = y1 & b, y3 = !y2;
      if (static_cast<int>(dut.x.word(0)) != x3 ||
          static_cast<int>(dut.y.word(0)) != y3)
        return 1;
    }
  }
  return 0;
}
EOF
    "${CXX}" -std=c++20 -O0 -I"${OUT}" -I"${INC}" \
      "${OUT}/driver_${model}.cpp" -o "${OUT}/run_${model}"
    "${OUT}/run_${model}"
  done
fi

echo "fuse_comb_essent_smoke: PASS"

