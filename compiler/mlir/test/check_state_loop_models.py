#!/usr/bin/env python3
"""State-loop lowering must not change behavior: emit each state fixture with
and without --state-loop, compile the same driver against both headers, and
require identical cycles/checksum (the drivers also assert a software model)."""

from __future__ import annotations

import argparse
import os
import re
import tempfile
from pathlib import Path

from _state_model_check import DEFAULT_BUILD, compile_cpp, emit, result

HERE = Path(__file__).resolve().parent
FIXTURES = (
    ("state_delay_tap_codegen.mlir", "state_delay_tap_model.cpp"),
    ("state_retime_codegen.mlir", "state_retime_model.cpp"),
    # Named stages become lazy tap probes (DelayLoop::TapView registration).
    ("state_loop_probe.mlir", "state_delay_tap_model.cpp"),
    # State wired through pyc.wire/pyc.assign must stay a dependency.
    ("state_wire_control.mlir", "state_wire_control_model.cpp"),
    # Fused commit walk: pending-only visits must keep every control shape
    # (port/comb/constant enable, two resets, always-marked lane, two pending
    # words, probe-bound lanes) identical to the per-object registers.
    ("state_fused_pending.mlir", "state_fused_pending_model.cpp"),
    # The same walk in a parent and in an instantiated child.
    ("state_fused_pending_hier.mlir", "state_fused_pending_hier_model.cpp"),
    # Control grouping follows a wire to its single driver: four lanes gated
    # by one port through direct/one-wire/two-wire operands form one RegLoop,
    # a lane gated by another port keeps its own.
    ("state_wire_fanout.mlir", "state_wire_fanout_model.cpp"),
)


def check_control_grouping(text: str, source: str) -> None:
    """RegLoop and DelayLoop control groups are keyed on the resolved control
    value, not on the SSA operand the state op reads, so lanes behind aliases
    of one driver share a loop (one rst/en read and one compute/commit call
    per control) while a lane gated by a different driver stays apart."""
    loops = re.findall(r"pyc::cpp::RegLoop (reg_loop_\d+)\b", text)
    if len(loops) != 2:
        raise AssertionError(
            f"{source}: expected 2 RegLoops (shared-en + other), got {len(loops)}")
    add = dict(re.findall(r"(reg_loop_\d+)\.add_lanes\(\{(.*?)\}\);",
                         text, re.S))
    # One entry per lane: {q.data(), d.data(), &rst, &en, init.data(), ...}.
    lane = r"\{\w+\.data\(\), \w+\.data\(\), &\w+, &\w+"
    lanes = {k: len(re.findall(lane, v)) for k, v in add.items()}
    if sorted(lanes.values()) != [1, 4]:
        raise AssertionError(
            f"{source}: expected reg lane counts [1, 4], got {sorted(lanes.values())}")
    delays = re.findall(r"pyc::cpp::DelayLoop (delay_loop_\d+)\b", text)
    if len(delays) != 1:
        raise AssertionError(
            f"{source}: expected 1 DelayLoop for the three same-depth lines, "
            f"got {len(delays)}")
    add = dict(re.findall(r"(delay_loop_\d+)\.add_lanes\(\{(.*?)\}\);",
                         text, re.S))
    lanes = {k: len(re.findall(lane, v)) for k, v in add.items()}
    if sorted(lanes.values()) != [3]:
        raise AssertionError(
            f"{source}: expected delay lane counts [3], got {sorted(lanes.values())}")


def check_pending_walk(text: str, source: str) -> None:
    """The fused walk visits a loop only when its pending bit is set, so every
    lane mark published by a comb result must arm the same loop in the same
    publish block, and every loop must own one pending bit."""
    if "_pyc_fused_loops" not in text:
        return
    marks = re.findall(
        r"_pyc_fused_pending\.data\(\) \+ (\d+)u, 0x([0-9a-f]+)ull", text)
    loops = re.findall(r"_pyc_fused_loops\[(\d+)\] = ", text)
    bits = [int(m, 16) for _, m in marks]
    if len(bits) != len(loops) or any(m & (m - 1) for m in bits) or 0 in bits:
        raise AssertionError(f"{source}: fused loops without a pending bit")
    if "__builtin_ctzll" not in text:
        raise AssertionError(f"{source}: pending walk is not bit-scanned")
    block, depth = [], 0
    for line in text.splitlines():
        if not block and re.match(r"\s*if \(pyc_comb_\d+ != ", line):
            block, depth = [line], 1
            continue
        if not block:
            continue
        block.append(line)
        depth += line.count("{") - line.count("}")
        if depth == 0:
            if "_pyc_lane_marks_" in block and not any(
                    "_pyc_fused_pending[" in b for b in block):
                raise AssertionError(
                    f"{source}: lane mark published without pending arm")
            block = []


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--pycc", type=Path, default=DEFAULT_BUILD / "pycc")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="pyc-state-loop-", dir="/tmp") as path:
        temp = Path(path)
        for source, driver in FIXTURES:
            outputs = {}
            for mode, flag in (("loop", "--state-loop=true"),
                               ("flat", "--state-loop=false")):
                header = temp / f"{source}.{mode}.hpp"
                emit(args.pycc, HERE / source, header, flag)
                text = header.read_text(encoding="utf-8")
                looped = "RegLoop " in text or "DelayLoop " in text
                if looped != (mode == "loop"):
                    raise AssertionError(f"{source} {mode}: loop lowering={looped}")
                if mode == "loop":
                    check_pending_walk(text, source)
                    if source == "state_wire_fanout.mlir":
                        check_control_grouping(text, source)
                i = text.find("if (_pyc_fused_rise)")
                j = text.find("void tick_commit()")
                if mode == "loop" and i >= 0 and j > i:
                    # The fused commit must stay single-phase and table-
                    # driven: direct_commit() with no per-lane emitted dirty
                    # tests. A fused loop whose lanes feed no comb (all
                    # fanout retimed away) legitimately emits a bare
                    # direct_commit() — the empty wake table + apply() would
                    # be dead code — so only pair tables with .apply() when
                    # one is emitted.
                    seg = text[i:j]
                    table_driven = "direct_commit()" in seg or \
                            "fused_commit(_pyc_comb_dirty)" in seg
                    if not table_driven or \
                            "_pyc_commit_changed_" in seg or \
                            ("FusedLaneWake<" in seg and ".apply(" not in seg):
                        raise AssertionError(
                            f"{source}: fused wake missing table-driven walk")
                for line in text.splitlines():
                    if "LaneWake" in line and \
                            line.count("{") != line.count("}"):
                        raise AssertionError(
                            f"{source}: unbalanced LaneWake table line")
                # The phased commit walk is table-driven too: no per-lane
                # emitted dirty tests on a reg loop's commit bitmap remain.
                if mode == "loop" and "_pyc_loop_dirty_" in text:
                    raise AssertionError(
                        f"{source}: stale per-lane reg loop commit walk")
                binary = temp / f"{source}.{mode}.bin"
                compile_cpp(args.cxx, header, binary, HERE / driver)
                outputs[mode] = result([str(binary)])
            if outputs["loop"] != outputs["flat"]:
                raise AssertionError(f"{source}: loop/flat mismatch {outputs}")
            cycles, checksum = outputs["loop"]
            print(f"{source}: loop == flat over {cycles} cycles "
                  f"(checksum={checksum})")


if __name__ == "__main__":
    main()
