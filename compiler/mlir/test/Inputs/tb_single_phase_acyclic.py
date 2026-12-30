from __future__ import annotations

import random

from pycircuit import Tb, module, testbench

CYCLES = 96
HOLD_FROM = 56
OUTPUTS = ("chain", "shift", "sync_q", "async_q", "fifo_q", "fifo_v", "afifo_q", "cdc_q", "child_q")


@module
def _child(m):
    clk = m.clock("clk")
    rst = m.reset("rst")
    d = m.input("d", width=8)
    q = m.out("q", clk=clk, rst=rst, width=8, init=0)
    q.set(d)
    m.output("q", q)


@module
def build(m):
    clk = m.clock("clk")
    rst = m.reset("rst")
    din = m.input("din", width=8)
    en = m.input("en", width=1)
    pop = m.input("pop", width=1)
    take = m.input("take", width=1)

    c0, c1, c2 = m.out("c0", clk=clk, rst=rst, width=8, init=0), m.out("c1", clk=clk, rst=rst, width=8, init=0), m.out("c2", clk=clk, rst=rst, width=8, init=0)
    c0.set(din)
    c1.set(c0.out())
    c2.set(c1.out())

    lanes = [m.out(f"lane{i}", clk=clk, rst=rst, width=8, init=i + 1) for i in range(8)]
    for i in range(7):
        lanes[i].set(lanes[i + 1].out())
    lanes[7].set(din)

    addr = m.out("addr", clk=clk, rst=rst, width=4, init=0)
    addr.set(addr.out() + 1)
    waddr = m.out("waddr", clk=clk, rst=rst, width=4, init=0)
    waddr.set(addr.out())
    wdata = m.out("wdata", clk=clk, rst=rst, width=8, init=0)
    wdata.set(din)
    wen = m.out("wen", clk=clk, rst=rst, width=1, init=0)
    wen.set(en)
    popr = m.out("popr", clk=clk, rst=rst, width=1, init=0)
    popr.set(pop)

    sync_q = m.out("sync_q", clk=clk, rst=rst, width=8, init=0, en=take)
    sync_q.set(
        m.sync_mem(
            clk,
            ren=wen.out(),
            raddr=addr.out(),
            wvalid=wen.out(),
            waddr=waddr.out(),
            wdata=wdata.out(),
            wstrb=wen.out(),
            depth=16,
            name="smem",
        )
    )
    async_q = m.out("async_q", clk=clk, rst=rst, width=8, init=0, en=take)
    async_q.set(
        m.async_mem(
            clk,
            raddr=addr.out(),
            wvalid=wen.out(),
            waddr=waddr.out(),
            wdata=wdata.out(),
            wstrb=wen.out(),
            depth=16,
            name="amem",
        )
    )

    _, out_valid, out_data = m.fifo(clk, rst, in_valid=wen.out(), in_data=wdata.out(), out_ready=popr.out(), depth=4)
    fifo_q = m.out("fifo_q", clk=clk, rst=rst, width=8, init=0, en=take)
    fifo_q.set(out_data)
    fifo_v = m.out("fifo_v", clk=clk, rst=rst, width=1, init=0, en=take)
    fifo_v.set(out_valid)

    _, _, afifo_data = m.async_fifo(
        clk, rst, clk, rst, in_valid=wen.out(), in_data=wdata.out(), out_ready=popr.out(), depth=4
    )
    afifo_q = m.out("afifo_q", clk=clk, rst=rst, width=8, init=0, en=take)
    afifo_q.set(afifo_data)

    cdc_q = m.out("cdc_q", clk=clk, rst=rst, width=8, init=0, en=take)
    cdc_q.set(m.cdc_sync(clk, rst, wdata.out(), stages=2))

    child_q = m.out("child_q", clk=clk, rst=rst, width=8, init=0, en=take)
    child_q.set(m.instance(_child, name="u_child", clk=clk, rst=rst, d=c2.out()))

    values = (c2, lanes[0], sync_q, async_q, fifo_q, fifo_v, afifo_q, cdc_q, child_q)
    for name, value in zip(OUTPUTS, values):
        m.output(name, value)


build.__pycircuit_name__ = "single_phase_acyclic"


@testbench
def tb(t: Tb) -> None:
    t.clock("clk")
    t.reset("rst", cycles_asserted=2, cycles_deasserted=1)
    t.timeout(CYCLES + 8)
    rng = random.Random(1)
    for i in range(CYCLES):
        held = i >= HOLD_FROM
        t.drive("din", 0x5A if held else rng.randrange(256), at=i)
        t.drive("en", 1 if held else rng.randrange(2), at=i)
        t.drive("pop", 1 if held else rng.randrange(2), at=i)
        t.drive("take", 1 if held else int(rng.randrange(4) != 0), at=i)
    t.print_every("o", start=8, ports=OUTPUTS)
    t.finish(at=CYCLES)
