"""Default (cycle-combine) C++ model: what it builds and what it rejects.

Builds real designs through the CLI, so it needs a staged toolchain
(PYCC and PYC_TOOLCHAIN_ROOT); skipped otherwise.
"""
from __future__ import annotations

import inspect
import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

_REPO = Path(__file__).resolve().parents[1]

pytestmark = pytest.mark.skipif(
    not (os.environ.get("PYCC") and os.environ.get("PYC_TOOLCHAIN_ROOT")),
    reason="needs PYCC and PYC_TOOLCHAIN_ROOT",
)

_HIER = '''
from pycircuit import Circuit, module

@module
def counter(m: Circuit) -> None:
    clk = m.clock("clk")
    rst = m.reset("rst")
    en = m.input("en", width=1)
    r = m.out("cnt", clk=clk, rst=rst, width=8, init=0)
    r.set(r + 1, when=en)
    m.output("q", r)

@module
def staged(m: Circuit) -> None:
    clk = m.clock("clk")
    rst = m.reset("rst")
    en = m.input("en", width=1)
    a = m.instance(counter, name="u_cnt", clk=clk, rst=rst, en=en)
    s = m.out("stage", clk=clk, rst=rst, width=8, init=0)
    s.set(a)
    m.output("q", a)
    m.output("d", s)

@module
def build(m: Circuit) -> None:
    clk = m.clock("clk")
    rst = m.reset("rst")
    en = m.input("en", width=1)
    u0 = m.instance(staged, name="u0", clk=clk, rst=rst, en=en)
    u1 = m.instance(staged, name="u1", clk=clk, rst=rst, en=en)
    t = m.out("top_stage", clk=clk, rst=rst, width=8, init=0)
    t.set(u0["d"])
    m.output("qa", u0["q"])
    m.output("qd", u1["d"])
    m.output("qt", t)
'''

_HIER_TB = '''
    t.clock("clk")
    t.reset("rst", cycles_asserted=2, cycles_deasserted=1)
    t.timeout(32)
    t.drive("en", 1, at=0)
    for c in range(8):
        t.expect("qa", c + 1, at=c)
        t.expect("qd", c, at=c)
        t.expect("qt", max(c - 1, 0), at=c)
    t.finish(at=8)
'''

_TWO_CLOCKS_ACROSS_INSTANCES = '''
from pycircuit import Circuit, module

@module
def counter(m: Circuit) -> None:
    clk = m.clock("clk")
    rst = m.reset("rst")
    r = m.out("cnt", clk=clk, rst=rst, width=8, init=0)
    r.set(r + 1)
    m.output("q", r)

@module
def build(m: Circuit) -> None:
    clk_a = m.clock("clk_a")
    clk_b = m.clock("clk_b")
    rst = m.reset("rst")
    m.output("qa", m.instance(counter, name="u0", clk=clk_a, rst=rst))
    m.output("qb", m.instance(counter, name="u1", clk=clk_b, rst=rst))
'''


def _build(tb: Path, out_dir: Path, *extra: str) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ, PYTHONPATH=str(_REPO / "compiler" / "frontend"), PYTHONDONTWRITEBYTECODE="1")
    cmd = [sys.executable, "-m", "pycircuit.cli", "build", str(tb), "--out-dir", str(out_dir),
           "--target", "cpp", "--jobs", "4", "--logic-depth", "256", *extra]
    return subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=900)


def _design(tmp_path: Path, design: str, tb_body: str) -> Path:
    (tmp_path / "design.py").write_text(design, encoding="utf-8")
    tb = tmp_path / "tb_design.py"
    tb.write_text(
        "import sys\nfrom pathlib import Path\nfrom pycircuit import Tb, testbench\n"
        "sys.path.insert(0, str(Path(__file__).resolve().parent))\n"
        "from design import build\n\n@testbench\ndef tb(t: Tb) -> None:" + tb_body,
        encoding="utf-8",
    )
    return tb


def _run(out_dir: Path) -> None:
    manifest = json.loads((out_dir / "project_manifest.json").read_text(encoding="utf-8"))
    res = subprocess.run([manifest["cpp_executable"]], cwd=out_dir, capture_output=True, text=True, timeout=300)
    assert res.returncode == 0, res.stderr


def _rejected(res: subprocess.CompletedProcess[str], needle: str) -> None:
    log = res.stdout + res.stderr
    assert res.returncode != 0
    assert needle in log, log[-2000:]


def test_hierarchy_builds_and_runs(tmp_path: Path) -> None:
    res = _build(_design(tmp_path, _HIER, _HIER_TB), tmp_path / "out")
    assert res.returncode == 0, (res.stdout + res.stderr)[-2000:]
    _run(tmp_path / "out")


def test_second_clock_across_instances_is_rejected(tmp_path: Path) -> None:
    tb = _design(tmp_path, _TWO_CLOCKS_ACROSS_INSTANCES,
                 '\n    t.clock("clk_a")\n    t.clock("clk_b")\n    t.timeout(8)\n    t.finish(at=2)\n')
    _rejected(_build(tb, tmp_path / "out"), "sub-instances must share")


def test_clock_used_as_a_value_is_rejected(tmp_path: Path) -> None:
    design = (
        "from pycircuit import Circuit, module\n\n@module\ndef build(m: Circuit) -> None:\n"
        '    m.output("c", m.clock("clk"))\n'
    )
    tb = _design(tmp_path, design, '\n    t.clock("clk")\n    t.timeout(8)\n    t.finish(at=2)\n')
    _rejected(_build(tb, tmp_path / "out"), "cannot be used as a value")


@pytest.mark.parametrize(
    ("example", "needle"),
    [
        ("fifo_loopback", "does not support fifo"),
        ("multiclock_regs", "every register, delay line and memory must share it"),
    ],
)
def test_unsupported_examples_are_rejected(tmp_path: Path, example: str, needle: str) -> None:
    rel = example if example.endswith(".py") else f"{example}/tb_{example}.py"
    _rejected(_build(_REPO / "designs" / "examples" / rel, tmp_path / "out"), needle)


def test_expect_has_a_single_observation_point(tmp_path: Path) -> None:
    design = (
        "from pycircuit import Circuit, module\n\n@module\ndef build(m: Circuit) -> None:\n"
        '    m.output("y", m.input("x", width=8) + 1)\n'
    )
    tb = _design(tmp_path, design, '\n    t.timeout(8)\n    t.expect("y", 3, at=0)\n    t.drive("x", 2, at=0)\n    t.finish(at=1)\n')
    from pycircuit import Tb

    assert "phase" not in inspect.signature(Tb.expect).parameters
    res = _build(tb, tmp_path / "out")
    assert res.returncode == 0, (res.stdout + res.stderr)[-2000:]
    _run(tmp_path / "out")


def test_clocked_external_module_gets_a_full_clock_pulse(tmp_path: Path) -> None:
    res = _build(_REPO / "designs" / "examples" / "ext_acc128_vl" / "tb_ext_acc128.py", tmp_path / "out")
    assert res.returncode == 0, (res.stdout + res.stderr)[-2000:]
    _run(tmp_path / "out")
