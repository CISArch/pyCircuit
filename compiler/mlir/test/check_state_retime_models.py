#!/usr/bin/env python3
"""Cross-check retimed C++ against unoptimized C++ (delay lines are C++-only)."""

from __future__ import annotations

import argparse
import os
import tempfile
from pathlib import Path

from _state_model_check import DEFAULT_BUILD, compile_cpp, emit, result

HERE = Path(__file__).resolve().parent


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--pycc", type=Path, default=DEFAULT_BUILD / "pycc")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()

    source = HERE / "state_retime_codegen.mlir"
    with tempfile.TemporaryDirectory(prefix="pyc-retime-", dir="/tmp") as path:
        temp = Path(path)
        opt_cpp = temp / "opt.hpp"
        cpp_stats = emit(args.pycc, source, opt_cpp)
        if (cpp_stats.get("reg_count") != 5 or cpp_stats.get("reg_bits") != 33):
            raise AssertionError(f"cpp: logical state changed: {cpp_stats}")
        if cpp_stats.get("retime_regions_rewritten") != 2:
            raise AssertionError(f"cpp: retiming stats mismatch: {cpp_stats}")
        header = opt_cpp.read_text(encoding="utf-8")
        if "DelayLoop " not in header and "pycDelayLine<" not in header:
            raise AssertionError("cpp: retiming emitted no delay line")

        # The driver carries an independent software model and asserts every
        # output each cycle; no unoptimized C++ reference arm is needed (and
        # needed.
        driver = HERE / "state_retime_model.cpp"
        compile_cpp(args.cxx, opt_cpp, temp / "opt_bin", driver)
        cycles, checksum = result([str(temp / "opt_bin")])
        print(
            "retiming verified: a 3-register computed pipeline -> one depth-3 "
            "history and two delayed i8 operands -> one i1 result state; "
            "optimized C++ matched the software model for "
            f"{cycles} cycles (checksum={checksum})"
        )

        # Forward retiming must keep every module output cycle-exact.
        forward_cpp = temp / "forward.hpp"
        forward_stats = emit(args.pycc, source, forward_cpp, "--retime-forward")
        if forward_stats.get("retime_forward_pushes", 0) <= 0:
            raise AssertionError(f"cpp: forward retiming pushed nothing: {forward_stats}")
        compile_cpp(args.cxx, forward_cpp, temp / "forward_bin", driver)
        if result([str(temp / "forward_bin")]) != (cycles, checksum):
            raise AssertionError("cpp: forward retiming changed the model outputs")

    # Fanout, reconvergence, enable mismatch and a loadable counter: the
    # retimed model must hash identically to the unretimed one every cycle.
    source = HERE / "state_retime_forward_codegen.mlir"
    driver = HERE / "state_retime_forward_model.cpp"
    with tempfile.TemporaryDirectory(prefix="pyc-retime-fwd-", dir="/tmp") as path:
        temp = Path(path)
        base_cpp = temp / "base.hpp"
        emit(args.pycc, source, base_cpp)
        compile_cpp(args.cxx, base_cpp, temp / "base_bin", driver)
        base = result([str(temp / "base_bin")])
        forward_cpp = temp / "forward.hpp"
        stats = emit(args.pycc, source, forward_cpp, "--retime-forward")
        compile_cpp(args.cxx, forward_cpp, temp / "forward_bin", driver)
        forward = result([str(temp / "forward_bin")])
        if forward != base:
            raise AssertionError(
                f"forward retiming changed outputs: base={base} forward={forward}")
        print(
            "forward retiming verified: serial/fanout/reconverge/mismatch/loop "
            f"outputs matched for {forward[0]} cycles (checksum={forward[1]}, "
            f"pushes={stats.get('retime_forward_pushes')})")


if __name__ == "__main__":
    main()
