#!/usr/bin/env python3
"""Flattening must not change behavior: emit the hierarchical fixture
hierarchical, flattened, and flattened without state loops, compile the same
driver against each header, and require identical cycles/checksum. Flattening
must also keep the per-module loop grouping (the cross-module register chain
stays two loop members) instead of fusing it into one."""

from __future__ import annotations

import argparse
import os
import tempfile
from pathlib import Path

from _state_model_check import DEFAULT_BUILD, compile_cpp, emit, result

HERE = Path(__file__).resolve().parent
SOURCE = "flatten_origin_models.mlir"
DRIVER = "flatten_origin_model.cpp"
MODES = (
    ("hier", ()),
    ("flat", ("--flatten",)),
    ("flat_noloop", ("--flatten", "--state-loop=false")),
)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--pycc", type=Path, default=DEFAULT_BUILD / "pycc")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="pyc-flatten-origin-", dir="/tmp") as path:
        temp = Path(path)
        outputs = {}
        loops = {}
        for mode, flags in MODES:
            header = temp / f"{SOURCE}.{mode}.hpp"
            emit(args.pycc, HERE / SOURCE, header, *flags)
            text = header.read_text(encoding="utf-8")
            loops[mode] = text.count("RegLoop ") + text.count("DelayLoop ")
            binary = temp / f"{SOURCE}.{mode}.bin"
            compile_cpp(args.cxx, header, binary, HERE / DRIVER)
            outputs[mode] = result([str(binary)])

        if len(set(outputs.values())) != 1:
            raise AssertionError(f"flatten changed behavior: {outputs}")
        if loops["flat"] != loops["hier"]:
            raise AssertionError(
                f"flatten changed loop grouping: hier={loops['hier']} "
                f"flat={loops['flat']}")
        if loops["flat_noloop"] != 0:
            raise AssertionError(f"state loops survived --state-loop=false: {loops}")
        cycles, checksum = outputs["flat"]
        print(f"{SOURCE}: hier == flat == flat_noloop over {cycles} cycles "
              f"(checksum={checksum}, loop members={loops['flat']})")


if __name__ == "__main__":
    main()
