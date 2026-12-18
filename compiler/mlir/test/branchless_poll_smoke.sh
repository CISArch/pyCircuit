#!/usr/bin/env bash
# Branchless change polls (--cpp-branchless-poll): off keeps the guarded
# compare-then-assign form, tick/publish/all rewrite the polls, and every mode
# still compiles and simulates to the same values.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"
CXX="${CXX:-c++}"
TEST="${ROOT}/compiler/mlir/test"
DESIGN="${TEST}/Inputs/branchless_poll.mlir"
DRIVER="${TEST}/Inputs/branchless_poll_driver.cpp"
FANOUT="${TEST}/Inputs/branchless_poll_fanout.py"
STATE_PY="${TEST}/Inputs/comb_dirty_state.py"
STATE_DRIVER="${TEST}/Inputs/comb_dirty_state_driver.cpp"
COUNTER_PY="${ROOT}/designs/examples/counter/counter.py"
FIFO_PY="${ROOT}/designs/examples/fifo_loopback/fifo_loopback.py"
OUT="${ROOT}/.pycircuit_out/gates/branchless_poll"

if [[ ! -x "${PYCC}" ]]; then
  if [[ -n "${PYC_GATE_RUN_ID:-}" ]]; then
    echo "fail: pycc not built at ${PYCC}" >&2
    exit 1
  fi
  echo "skip: pycc not built at ${PYCC}" >&2
  exit 0
fi

INC="${ROOT}/.pycircuit_out/toolchain/install/include"
rm -rf "${OUT}"
mkdir -p "${OUT}"
export PYTHONPATH="${ROOT}/compiler/frontend:${PYTHONPATH:-}"

fail() { echo "fail: $1" >&2; exit 1; }
require() { grep -qF -- "$1" "$2" || fail "$3"; }

# Emit one design in off/all, build its driver against each, then diff the
# two runs. Extra arguments are forwarded to pycc.
run_modes() {
  local name="$1" input="$2" driver="$3" module="$4"
  shift 4
  for mode in off all; do
    mkdir -p "${OUT}/${name}/${mode}"
    "${PYCC}" "${input}" --emit=cpp --cpp-branchless-poll="${mode}" "$@" \
      -o "${OUT}/${name}/${mode}/${module}.cpp"
    "${CXX}" -std=c++17 -O0 -pthread -I"${OUT}/${name}/${mode}" -I"${INC}" \
      "${driver}" -o "${OUT}/run_${name}_${mode}"
    "${OUT}/run_${name}_${mode}" > "${OUT}/${name}_${mode}.out"
  done
  cmp "${OUT}/${name}_off.out" "${OUT}/${name}_all.out"
}

# Guarded reference plus the three rewrite modes: emit, build and simulate.
for mode in off tick publish all; do
  mkdir -p "${OUT}/${mode}"
  "${PYCC}" "${DESIGN}" --emit=cpp -o "${OUT}/${mode}/branchless_poll.cpp" \
    --cpp-branchless-poll="${mode}"
  "${CXX}" -std=c++17 -O0 -I"${OUT}/${mode}" -I"${INC}" "${DRIVER}" \
    -o "${OUT}/run_${mode}"
  "${OUT}/run_${mode}" > "${OUT}/${mode}.out"
done
for mode in tick publish all; do cmp "${OUT}/off.out" "${OUT}/${mode}.out"; done
require "ok branchless poll semantics" "${OUT}/off.out" "off mode changed values"

cmp -s "${OUT}/off/branchless_poll.cpp" "${OUT}/tick/branchless_poll.cpp" &&
  fail "tick mode emitted the same text as off"
require '|=' "${OUT}/all/branchless_poll.cpp" "all mode kept the guarded polls"
[[ $(grep -c 'if (' "${OUT}/all/branchless_poll.cpp") -lt \
   $(grep -c 'if (' "${OUT}/off/branchless_poll.cpp") ]] ||
  fail "all mode did not drop any guard"

# An unknown mode is rejected instead of silently falling back to off.
"${PYCC}" "${DESIGN}" --emit=cpp --cpp-branchless-poll=bogus \
  -o "${OUT}/bogus.cpp" > "${OUT}/bogus.log" 2>&1 && fail "bogus mode exited zero"
require "unknown --cpp-branchless-poll mode: bogus" "${OUT}/bogus.log" \
  "bogus mode was not rejected"

# Without the flag the emitter must stay byte-identical to --cpp-branchless-poll=all.
mkdir -p "${OUT}/default"
for design in "${COUNTER_PY}" "${FIFO_PY}"; do
  python3 -m pycircuit.cli emit "${design}" \
    -o "${OUT}/default/$(basename "${design}" .py).pyc"
done
for input in "${DESIGN}" "${OUT}/default/counter.pyc" "${OUT}/default/fifo_loopback.pyc"; do
  "${PYCC}" "${input}" --emit=cpp --cpp-branchless-poll=all -o "${OUT}/default/tagged.cpp"
  "${PYCC}" "${input}" --emit=cpp -o "${OUT}/default/plain.cpp"
  cmp "${OUT}/default/tagged.cpp" "${OUT}/default/plain.cpp"
done

# A >64-comb fanout crosses one dirty word: those publishes keep their guard
# or their changed mask, and the parallel instance pool keeps the values.
python3 "${FANOUT}" > "${OUT}/fanout.mlir"
run_modes fanout "${OUT}/fanout.mlir" "${DRIVER}" branchless_poll \
  --cpp-parallel-instances=2
fanout="${OUT}/fanout/all/branchless_poll.cpp"
require "ForkJoinPool<2>" "${fanout}" "parallel instances did not fork"
grep -B2 -F '_pyc_direct_fanout_pyc_comb_' "${fanout}" | grep -q 'if (' ||
  fail "multi-word comb publish lost its guard"
grep -A2 -F '_pyc_direct_fanout_pyc_instance_' "${fanout}" |
  grep -qF '_pyc_wake[_pyc_w] |= _pyc_m & (0ull - (unsigned long long)(_pyc_inst_result_changed))' ||
  fail "multi-word instance wake lost its changed mask"

# A lane-marked publish is guarded: the lane is marked only on a real change.
mkdir -p "${OUT}/state"
python3 -m pycircuit.cli emit "${STATE_PY}" -o "${OUT}/state/comb_dirty_state.pyc"
run_modes state "${OUT}/state/comb_dirty_state.pyc" "${STATE_DRIVER}" comb_dirty_state
grep -A2 -E '^    if \(pyc_comb_[0-9]+ != ' "${OUT}/state/all/comb_dirty_state.cpp" |
  grep -q '_pyc_lane_marks_' || fail "lane-marked publish lost its guard"

# Stateful two-phase tick: the branchless tick poll keeps the same values.
mkdir -p "${OUT}/fifo"
cat > "${OUT}/fifo/driver.cpp" <<'CPP'
#include "fifo_loopback.cpp"

#include <iostream>

int main() {
  pyc::gen::fifo_loopback dut;
  dut.out_ready = pyc::cpp::Wire<1>(1);
  unsigned seen = 0;
  for (unsigned i = 0; i < 16; ++i) {
    dut.clk = pyc::cpp::Wire<1>(i & 1);
    dut.in_valid = pyc::cpp::Wire<1>((i >> 1) & 1);
    dut.in_data = pyc::cpp::Wire<8>((i * 7 + 1) & 0xff);
    dut.eval(); dut.tick_sample(); dut.tick_commit(); dut.eval();
    seen += dut.out_valid.word(0);
    std::cout << dut.in_ready.word(0) << " " << dut.out_valid.word(0) << " "
              << dut.out_data.word(0) << "\n";
  }
  return seen ? 0 : 1;
}
CPP
run_modes fifo "${OUT}/default/fifo_loopback.pyc" "${OUT}/fifo/driver.cpp" fifo_loopback
require '_pyc_tick_dirty_pyc_fifo_1_inst |=' "${OUT}/fifo/all/fifo_loopback.cpp" \
  "stateful tick poll was not rewritten"

echo "ok branchless poll: $(cat "${OUT}/off.out")"
