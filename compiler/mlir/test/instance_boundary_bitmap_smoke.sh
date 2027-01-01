#!/usr/bin/env bash
# Boundary dirty-bitmap protocol between a parent and a stateful child in the
# C++ emitter (see isBoundaryChild / instBoundary in CppEmitter.cpp).
#
# A parent force-invalidates a stateful child after every clock edge. Before
# this protocol that meant a full child eval() (including its input-port
# relay, 27 compares on CSRFile) followed by a sweep comparing every child
# output in the parent (231 on CSRFile), 99% of which had not moved.
#
# Now the child keeps _pyc_out_dirty[words]: one bit per output port, set by
# a guarded store when the port's value actually changes. The parent's
# instance helper copies and clears the bitmap and visits only the set bits.
# The child's eval() compares its input ports once at entry, so the forced
# re-entry after a clock edge runs a port relay only when the port changed.
#
# Gate:
#  1. the fixture reaches the protocol (child: bitmap; parent: packed cache,
#     bitmap sweep spanning 2 words);
#  2. the child's relay is dispatched from its dirty bit, which only the
#     entry scan of the input ports sets, and no second entry point or
#     per-comb input snapshot is emitted;
#  3. the nested case: the child is a parent too (it has a stateful
#     grandchild), so its eval() must still run its own instance helper,
#     which is itself on the protocol;
#  4. the driven model is semantically right after every eval() (software
#     model of the registers), on both clock edges, through reset release;
#  5. the run is identical with -DPYC_DISABLE_INSTANCE_EVAL_CACHE, i.e. the
#     protocol changes no observable behaviour;
#  6. a parallel parent (--cpp-parallel-instances, which needs two sibling
#     instances) stays off the protocol -- wake-deferring helpers, no bitmap
#     sweep -- and runs like the serial emission.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/install/bin/pycc}"
CXX="${CXX:-c++}"
PYTHON3="${PYTHON3:-python3}"
OUT="${PYC_INSTANCE_BOUNDARY_BITMAP_OUT:-${ROOT}/.pycircuit_out/gates/instance_boundary_bitmap}"
INPUT="${ROOT}/compiler/mlir/test/Inputs/instance_boundary_bitmap.mlir"
DRIVER="${ROOT}/compiler/mlir/test/Inputs/instance_boundary_bitmap_driver.cpp"
RT="${ROOT}/.pycircuit_out/toolchain/install/include"

rm -rf "${OUT}"
mkdir -p "${OUT}"

"${PYCC}" "${INPUT}" --emit=cpp --logic-depth=256 -o "${OUT}/instance_boundary_bitmap.cpp"

"${PYTHON3}" - "${OUT}/instance_boundary_bitmap.cpp" <<'PY'
import re
import sys

text = open(sys.argv[1], encoding="utf-8").read()


def struct_body(name):
    m = re.search(r"^struct " + re.escape(name) + r" \{\n(.*?)^\};", text, re.S | re.M)
    if not m:
        raise SystemExit(f"struct {name} not found")
    return m.group(1)


def fn_body(body, name):
    mm = re.search(r"^  (?:inline )?(?:void|bool) " + re.escape(name) + r"\([^)]*\)(?: \{)? *\{\n", body, re.M)
    if not mm:
        return None
    depth = 1
    i = mm.end()
    while depth:
        c = body[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1
    return body[mm.end():i - 1]


child = struct_body("BChild")
top = struct_body("BTop")

# 1. the child is a boundary child: a 2-word bitmap (74 outputs).
m = re.search(r"^  std::array<std::uint64_t, (\d+)> _pyc_out_dirty\{\};", child, re.M)
assert m and m.group(1) == "2", f"child bitmap must span 2 words, got {m.group(1) if m else None}"

# Every child output store is guarded and sets its own bit; none is bare.
bare = re.findall(r"^    (q\d+|konst|relay|grand) = pyc_\w+;\n", child, re.M)
assert not bare, f"unguarded child output stores: {bare[:5]}"
guarded = re.findall(r"^    if \((\w+) != (\w+)\) \{ \1 = \2; _pyc_out_dirty\[(\d)\] \|= 0x([0-9a-f]+)ull; \}\n", child, re.M)
assert len(guarded) == 74, f"expected 74 guarded output stores, got {len(guarded)}"
# Bit index follows the port's position in the result list: q0 -> word 0 bit 0,
# q64 -> word 1 bit 0, relay (port 72) -> word 1 bit 8, grand (port 73) -> bit 9.
by_port = {g[0]: (int(g[2]), int(g[3], 16)) for g in guarded}
assert by_port["q0"] == (0, 0x1), by_port["q0"]
assert by_port["q63"] == (0, 1 << 63), by_port["q63"]
assert by_port["q64"] == (1, 0x1), by_port["q64"]
assert by_port["konst"] == (1, 0x80), by_port["konst"]
assert by_port["relay"] == (1, 0x100), by_port["relay"]
assert by_port["grand"] == (1, 0x200), by_port["grand"]

# 2. the relay is an identity comb on an input port: eval() compares the port
# once at entry and marks the combs that read it, and the dispatcher runs the
# relay from its dirty bit. No input snapshot and no second entry point.
ev = fn_body(child, "eval")
assert ev is not None, "child must define eval()"
scan = re.search(r"^    if \(d != (_pyc_port_in_\d+)\) \{\n      \1 = d;\n      _pyc_comb_dirty\.markWordUnchecked\(0u, (0x[0-9a-f]+ull)\);\n    \}\n", ev, re.M)
assert scan, "eval() must compare the input port once and mark its readers"
assert "eval_comb_0();" in ev and "_pyc_comb_dirty.take(0u); eval_comb_0();" in ev, "the relay must be dispatched from its dirty bit"
assert "eval_state_only" not in text, "no eval_state_only() is emitted any more"
assert not re.search(r"_pyc_comb_\d+_input_\d+", text), "no per-comb input snapshot"

# 2b. the nested case: the child is a parent too. Its eval() must still run
# its own instance helper, and that helper is itself on the protocol (the
# grandchild is a stateful callee, so a boundary child).
grand = struct_body("BGrand")
assert re.search(r"^  std::array<std::uint64_t, 1> _pyc_out_dirty\{\};", grand, re.M), "grandchild must be a boundary child"
nested = fn_body(child, "eval_instance_cached_0")
assert nested is not None, "child must have an instance helper for the grandchild"
assert "u_grand__inst->eval();" in nested, "nested helper must call eval()"
assert "std::uint64_t _pyc_out_dirty[1];" in nested, "nested helper must sweep through the bitmap"
assert ev.count("eval_instance_cached_0();") == 1, "eval() must run the nested instance helper exactly once"
# The child's tick_commit() invalidates the grandchild the same way the top
# invalidates the child.
tcc = fn_body(child, "tick_commit")
assert tcc is not None and "u_grand__inst_eval_cache_valid = false;" in tcc, \
    "child's tick_commit() must invalidate the grandchild's cache"
# The grandchild has clock-only operands (p0..p11 unread, clk): those are left
# out of its packed input words. Only rst and d are packed, in that order.
packed = re.findall(r"appendPackedWireWords\(_pyc_inputs, _pyc_inputs_off, (\w+)\)", nested)
assert packed == ["rst", "d"], f"grandchild's packed inputs must be exactly rst, d: {packed}"

# 3. the parent uses the protocol: packed cache and bitmap sweep.
helper = fn_body(top, "eval_instance_cached_0")
assert helper is not None, "parent must have the instance helper"
assert "_eval_cache_words != _pyc_inputs" in helper, "parent must use the packed input cache"
assert "u_child__inst->eval();" in helper, "parent must re-enter the child through eval()"
assert "eval_state_only" not in helper, "parent must not call eval_state_only()"
sweep = helper[helper.index("std::uint64_t _pyc_out_dirty[2];"):]
for w in (0, 1):
    assert f"_pyc_out_dirty[{w}] = u_child__inst->_pyc_out_dirty[{w}];" in sweep, f"word {w} not read"
    assert f"u_child__inst->_pyc_out_dirty[{w}] = 0;" in sweep, f"word {w} not cleared"
    assert f"if (_pyc_out_dirty[{w}] != 0) {{" in sweep, f"word {w} not skipped when clean"
assert sweep.count("__builtin_ctzll(_pyc_bits)") == 2, "one ctz loop per word"
# Cases are numbered by bit within the word: 64 in word 0, 10 in word 1.
assert len(re.findall(r"case \d+: \{", sweep)) == 74, "one case per output port"
assert len(re.findall(r"case 63: \{", sweep)) == 1, "word 0 ends at bit 63"
# Word 1's first case is bit 0 of that word = port q64; its body publishes q64.
w1 = sweep[sweep.index("if (_pyc_out_dirty[1] != 0) {"):]
case0 = w1[w1.index("case 0: {"):w1.index("} break;", w1.index("case 0: {"))]
assert "pyc_instance_" in case0 and " != u_child__inst->q64" in case0, \
    "word 1 bit 0 must be port q64"
# ...and its last case is bit 9 = the grandchild's output.
case9 = w1[w1.index("case 9: {"):w1.index("} break;", w1.index("case 9: {"))]
assert "pyc_instance_" in case9 and " != u_child__inst->grand" in case9, \
    "word 1 bit 9 must be port grand (the nested instance's output)"
# The forced invalidation drops the cache, so the helper re-enters the child.
tc = fn_body(top, "tick_commit")
assert tc is not None and "u_child__inst_eval_cache_valid = false;" in tc, "tick_commit() must invalidate the child's cache"
print("emit checks passed")
PY

# build_and_run <name> <include dir> <extra flags...>: compile the driver
# against the emission in <include dir>, run it, and keep the output line.
build_and_run() {
  local name=$1 incdir=$2
  shift 2
  "${CXX}" -std=c++17 -O1 -I"${RT}" -I"${incdir}" "$@" \
    -x c++ "${DRIVER}" -o "${OUT}/run_${name}"
  "${OUT}/run_${name}" > "${OUT}/${name}.txt" || true
  if grep -q "SEMANTIC FAILURES" "${OUT}/${name}.txt"; then
    echo "fail: ${name} has semantic failures" >&2
    head -12 "${OUT}/${name}.txt" >&2
    exit 1
  fi
  if ! grep -q "^cycles=96 checksum=" "${OUT}/${name}.txt"; then
    echo "fail: ${name} did not complete" >&2
    cat "${OUT}/${name}.txt" >&2
    exit 1
  fi
  echo "${name}: $(tail -1 "${OUT}/${name}.txt")"
}

# proto: the protocol. nocache: the same emission with the instance cache
# compiled out (child re-evaluated on every eval(), full output sweep).
build_and_run proto "${OUT}"
build_and_run nocache "${OUT}" -DPYC_DISABLE_INSTANCE_EVAL_CACHE
if ! cmp -s "${OUT}/proto.txt" "${OUT}/nocache.txt"; then
  echo "fail: boundary protocol run differs from the cache-disabled run" >&2
  diff "${OUT}/proto.txt" "${OUT}/nocache.txt" >&2
  exit 1
fi

# 6. the parallel parent. With two sibling instances the emitter applies
# --cpp-parallel-instances: the helper takes the wake-deferring signature and
# is not on the protocol (no bitmap sweep). Its run must match the serial emission
# of the same two-instance design. Both return the sibling's konst as a 75th
# port, so the driver is compiled with -DPYC_TWO_INSTANCES.
GEN="${ROOT}/compiler/mlir/test/Inputs/gen_instance_boundary_bitmap.py"
mkdir -p "${OUT}/par" "${OUT}/ser"
"${PYTHON3}" "${GEN}" --second-instance > "${OUT}/two.mlir"
"${PYCC}" "${OUT}/two.mlir" --emit=cpp --logic-depth=256 \
  --cpp-parallel-instances=2 -o "${OUT}/par/instance_boundary_bitmap.cpp"
"${PYCC}" "${OUT}/two.mlir" --emit=cpp --logic-depth=256 \
  -o "${OUT}/ser/instance_boundary_bitmap.cpp"
"${PYTHON3}" - "${OUT}/par/instance_boundary_bitmap.cpp" <<'PY'
import re
import sys

text = open(sys.argv[1], encoding="utf-8").read()
m = re.search(r"^struct BTop \{\n(.*?)^\};", text, re.S | re.M)
assert m, "struct BTop not found"
top = m.group(1)
assert len(re.findall(r"^  inline bool eval_instance_cached_\d+\(std::uint64_t \*_pyc_wake\) \{", top, re.M)) == 2, \
    "a parallel parent's helpers must take the wake buffer"
for line in top.splitlines():
    assert "std::uint64_t _pyc_out_dirty[" not in line, "a parallel parent must not sweep the bitmap"
print("parallel emit checks passed")
PY
build_and_run par "${OUT}/par" -pthread -DPYC_TWO_INSTANCES -DPYC_PARALLEL_PARENT
build_and_run ser "${OUT}/ser" -DPYC_TWO_INSTANCES
if ! cmp -s "${OUT}/par.txt" "${OUT}/ser.txt"; then
  echo "fail: parallel parent run differs from the serial run" >&2
  diff "${OUT}/par.txt" "${OUT}/ser.txt" >&2
  exit 1
fi
echo "instance_boundary_bitmap: pass"
