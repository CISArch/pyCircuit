#!/usr/bin/env bash
# Early-out gate around the comb dispatch of eval() in the partial-schedule
# branch of the C++ emitter (hasFullTopo == false).
#
# When everything the dispatch loop emits is the dirty-bit dispatch of a comb
# or an inline primitive in one dirty word, the whole loop is dead whenever
# that word is clean. The emitter then opens it with
#     if (!_pyc_comb_dirty.wordClean(0u)) {
# and one probe replaces walking every guard.
#
# The gate must be absent whenever the loop has anything else to run: a
# plain wire op, a comb or an inline primitive polled inside the loop, an
# assert or the block-order loop all execute regardless of dirty state.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/install/bin/pycc}"
OUT="${PYC_EVAL_COMB_PASS_GATE_OUT:-${ROOT}/.pycircuit_out/gates/eval_comb_pass_gate}"
INPUT="${ROOT}/compiler/mlir/test/Inputs/eval_comb_pass_gate.mlir"
INC="${ROOT}/.pycircuit_out/toolchain/install/include"

rm -rf "${OUT}"
mkdir -p "${OUT}"

# The Rocket shape (gate present), a comb polled inside the pass and the
# block-order loop (gate absent) are the three shapes the gate must tell
# apart.
"${PYCC}" "${INPUT}" --emit=cpp --logic-depth=256 --fuse-comb-partition=essent \
  -o "${OUT}/eval_comb_pass_gate.cpp"
# The same fixture under the signature partitioner folds the relay into the
# wire reader, which leaves a comb cycle and the block-order loop. That loop
# must keep running its unconditional work: no gate.
"${PYCC}" "${INPUT}" --emit=cpp --logic-depth=256 --fuse-comb-partition=signature \
  -o "${OUT}/blockorder.cpp"

# The two shapes without the gate and the one with it.
# eval_comb_pass_gate.mlir: every comb the loop dispatches is in dirty word
# 0, but its instance polls the module reset and its relay comb polls its
# ports inside the loop, so the loop cannot be skipped.
"${PYCC}" "${INPUT}" --emit=cpp --logic-depth=256 --fuse-comb-partition=essent \
  -o "${OUT}/polled_prim.cpp"
# The same fixture under the signature partitioner folds the relay into the
# wire reader, which leaves a comb cycle and the block-order loop. That loop
# must keep running its unconditional work: no gate.
"${PYCC}" "${INPUT}" --emit=cpp --logic-depth=256 --fuse-comb-partition=signature \
  -o "${OUT}/blockorder.cpp"
# Two instances without a polled input close the wire loop: nothing in the
# loop is polled and every dispatched bit is in word 0, so the gate opens it.
"${PYCC}" "${ROOT}/compiler/mlir/test/Inputs/comb_cycle_cross_instance_false_scc.mlir" \
  --emit=cpp --logic-depth=256 -o "${OUT}/gated.cpp"

python3 - "${OUT}" <<'PY'
import re
import sys


def eval_body(path, struct):
    """Body of the first eval() of `struct` in the file (by brace matching)."""
    text = open(path, encoding="utf-8").read()
    m = re.search(r"^struct " + struct + r" \{\n(.*?)^\};", text, re.S | re.M)
    if not m:
        raise SystemExit(f"struct {struct} not found in {path}")
    body = m.group(1)
    mm = re.search(r"^  void eval\(\) \{\n", body, re.M)
    depth, i = 1, mm.end()
    while depth:
        c = body[i]
        depth += (c == "{") - (c == "}")
        i += 1
    return body[mm.end():i - 1]


GATE = re.compile(r"if \(!_pyc_comb_dirty\.wordClean\((\d+)u\)\) \{")


def gate_word(ev):
    """Dirty word the gate tests, else None. The gate opens the dispatch
    loop; its closing brace is checked by compiling the model below."""
    lines = [l for l in ev.split("\n") if l.strip()]
    loops = [i for i, l in enumerate(lines)
             if re.fullmatch(r" *for \(unsigned _pyc_iter = 0; ; \+\+_pyc_iter\) \{", l)]
    if len(loops) != 1:
        raise SystemExit("fixture must take the partial-schedule loop")
    first = loops[0]
    if first == 0 or not GATE.fullmatch(lines[first - 1].strip()):
        return None
    return int(GATE.fullmatch(lines[first - 1].strip()).group(1))


out = sys.argv[1]
gated = eval_body(out + "/gated.cpp", "Top")
word = gate_word(gated)
if word is None:
    raise SystemExit("gate missing around the dispatch loop")
for stmt in re.findall(r"_pyc_comb_dirty\.(?:test|take)\((\d+)u\)", gated):
    if int(stmt) // 64 != word:
        raise SystemExit(f"gate covers word {word} but dispatches bit {stmt} in another word")
# A polled primitive or comb and the block-order loop each disable the gate.
for name, struct in (("polled_prim", "CombPassGate"), ("blockorder", "CombPassGate")):
    ev = eval_body(out + "/" + name + ".cpp", struct)
    if gate_word(ev) is not None:
        raise SystemExit(f"gate emitted for {name}")
print("eval_comb_pass_gate: structure ok")
PY

INC="${ROOT}/.pycircuit_out/toolchain/install/include"
"${CXX:-c++}" -std=c++17 -O0 -I"${OUT}" -I"${INC}" \
  -o "${OUT}/eval_comb_pass_gate" \
  "${ROOT}/compiler/mlir/test/Inputs/eval_comb_pass_gate_driver.cpp"

# Golden line captured from the dev emitter with the step() driver.
want='cycles=64 checksum=67163 relay_last=187 o_last=123 b_last=192 konst_last=7'
out="$(PYC_SIM_FAST=0 "${OUT}/eval_comb_pass_gate" | grep -v '^T ')"
if [[ "${out}" != "${want}" ]]; then
  echo "fail: model output changed" >&2
  echo "got:  ${out}" >&2
  echo "want: ${want}" >&2
  exit 1
fi
echo "eval_comb_pass_gate: simulation ok"

echo "ok: eval_comb_pass early-out gate"
