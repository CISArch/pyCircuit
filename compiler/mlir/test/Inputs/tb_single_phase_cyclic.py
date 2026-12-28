from __future__ import annotations

import random

from pycircuit import Tb, module, testbench

CYCLES = 96
HOLD_FROM = 56
OUTPUTS = ("swap_a", "swap_b", "ring", "sync_ptr", "async_ptr")


@module
def build(m):
    clk = m.clock("clk")
    rst = m.reset("rst")
    din = m.input("din", width=8)
    en = m.input("en", width=1)

    a, b = m.out("a", clk=clk, rst=rst, width=8, init=1), m.out("b", clk=clk, rst=rst, width=8, init=2)
    a.set(b.out())
    b.set(a.out())

    ring = [m.out(f"ring{i}", clk=clk, rst=rst, width=8, init=16 + i) for i in range(8)]
    for i in range(8):
        ring[i].set(ring[(i + 1) % 8].out())

    sync_ptr = m.out("sync_ptr", clk=clk, rst=rst, width=8, init=3)
    sync_ptr.set(
        m.sync_mem(
            clk,
            ren=en,
            raddr=sync_ptr.out(),
            wvalid=en,
            waddr=sync_ptr.out(),
            wdata=din,
            wstrb=en,
            depth=256,
            name="smem",
        )
    )
    async_ptr = m.out("async_ptr", clk=clk, rst=rst, width=8, init=5)
    async_ptr.set(
        m.async_mem(
            clk,
            raddr=async_ptr.out(),
            wvalid=en,
            waddr=async_ptr.out(),
            wdata=din,
            wstrb=en,
            depth=256,
            name="amem",
        )
    )

    for name, value in zip(OUTPUTS, (a, b, ring[0], sync_ptr, async_ptr)):
        m.output(name, value)


build.__pycircuit_name__ = "single_phase_cyclic"


@testbench
def tb(t: Tb) -> None:
    t.clock("clk")
    t.reset("rst", cycles_asserted=2, cycles_deasserted=1)
    t.timeout(CYCLES + 8)
    rng = random.Random(2)
    for i in range(CYCLES):
        held = i >= HOLD_FROM
        t.drive("din", 0x5A if held else rng.randrange(256), at=i)
        t.drive("en", 1 if held else rng.randrange(2), at=i)
    t.print_every("o", start=8, ports=OUTPUTS)
    t.finish(at=CYCLES)
