# tools/op_probe — per-cycle comb op accounting

测量专用工具：对一份生成的 Rocket `TestHarness` C++ 模型做只读插桩，统计选中的 driver cycle 内
- comb 块体**实际执行**了多少 op；
- 按「变化叶输入锥」口径，**理论上必须重算**（must-compute）多少 op；
- 按负载 / cycle / 块 / op 类型分解，并输出 Markdown 报告。

它不改编译器、运行时或模型语义；业务代码只存在于本目录，要求配套的 generated C++ 目录与
runtime 头目录来自同一个 pyCircuit 提交。

## 快速开始

在 pyCircuit 测量分支根目录下：

```bash
python3 tools/op_probe/op_probe.py all \
  --work-dir /tmp/op_probe_run \
  --cpp-dir <path-to-generated-cpp-dir> \
  --runtime-dir runtime \
  --images-dir <path-to-bench-images-dir> \
  --ir <path-to-final-flat.mlir> \
  --result-json <path-to-result.json> \
  --docker-image <container-image> \
  --jobs 16
```

- `--cpp-dir`：生成的 C++ 模型源码目录（含 `TestHarness.hpp` 与 `TestHarness__*.cpp`；即
  `pycc --emit=cpp --flatten` 的输出目录）。
- `--runtime-dir`：与模型匹配的 `runtime/` 根目录；默认取当前分支的 `runtime/`。
- `--images-dir`：baseline 镜像目录（含 `<workload>.img`）。
- `--ir`（可选）：最终扁平化 MLIR；用于同时报告设计总 op 数；不传则只报告 comb 块体 ops。
- `--result-json`：含 `rows[].variant` 与 `rows[].simulated_cycles` 的结果 JSON；用每个负载的
  `simulated_cycles` 自动生成 8 个选中 cycle（1000、5%、25%、50%/50%+1/50%+2、75%、95%），并在运行后
  校验实测 cycles 与之完全一致。
- `--plan`：也可手写计划替代 `--result-json`，TSV 每行 `workload<TAB>cycles_csv<TAB>expected_cycles`；
  或 JSON（映射 `{"multiply": {"cycles": [...], "expected": 291955}}`）。
- `--docker-image`：可选；指定后在容器内编译/运行，避免宿主 GCC/glibc 版本差异。不指定则在宿主用
  `--gxx`（默认 `g++`）编译。编译需要 C++20；模型 TU 用 `-O3`，driver 用 `-O0`。

## 分阶段复用

`all` 等价于依次执行 prepare / build / run / analyze。二进制编译耗时数分钟但只需一次；
之后换 cycle 计划或重新分析只需重跑 run/analyze：

```bash
# 1) 解析模型、生成插桩源码与计划（约 1 秒）
python3 tools/op_probe/op_probe.py prepare --work-dir <dir> --cpp-dir <cpp> \
  --images-dir <images> --ir <final.mlir> --result-json <result.json>

# 2) 编译插桩模型（仅首次；模型 TU -O3，driver -O0）
python3 tools/op_probe/op_probe.py build --work-dir <dir> --docker-image <container-image> --jobs 16

# 3) 运行选中 cycle（并行跑所有 workload）
python3 tools/op_probe/op_probe.py run --work-dir <dir>

# 4) 生成 analysis.json / summary.json / report.md
python3 tools/op_probe/op_probe.py analyze --work-dir <dir> --print-summary
```

换 cycle 计划（已经 build 过）：

```bash
python3 tools/op_probe/op_probe.py run --work-dir <dir> --plan my_plan.tsv
python3 tools/op_probe/op_probe.py analyze --work-dir <dir>
```

## 输出

`<work-dir>/`：

| 文件 | 内容 |
|---|---|
| `report.md` | 中文报告：静态盘点、逐拍表、按负载汇总、Top 浪费块、op 类型分解 |
| `analysis.json` | 每个 workload 每个 cycle 的完整计数与 eff_by_type |
| `summary.json` | 按负载均值/范围、块/类型聚合、验证字段 |
| `run_result.json` | 每个 workload 的实测 cycles / verdict / 耗时 |
| `data/<workload>.probe` | 原始 probe 事件（CYCLE / EV 行） |
| `logs/<workload>.log` | driver 输出（含 RESULT 行） |
| `src/` | 注入了 `pyc_op_probe` 调用的模型源码、meta、driver、probe runtime |
| `build.sh`, `run.sh`, `plan.tsv`, `model.json`, `config.json` | 可复现中间产物 |

## 口径

- **实际执行 ops**：选中 driver cycle（当前 dev 一次 `TestHarness::step()` 调用内的 eval/tick 序列；
  旧模型对应 posedge+negedge 序列）里，穿过入口 guard、真正执行函数体的 `eval_comb_N` 块体所包含的
  IR body op 逐次累加；同一块一拍多跑重复计。
- **理论有效 ops（must-compute）**：对每次块体执行，比较该块所有非恒定叶输入与**该块上次执行时**
  的快照；若某 op 的传递叶输入锥与变化的叶集合相交，则该 op 必须重算。稳态下常量 op 的锥为空，
  不计有效；首次执行（该块第一次进入）整块计有效；报告会列出选中 cycle 的 first 次数。
- 不计入：调度器、块入口 guard 比较、publish/脏位标记、state/tick 更新；本工具统计的是
  IR op 数而非机器指令数（op 无位宽/指令成本权重）。

## 支持的生成码形状

- 生成 C++ 的类名为 `TestHarness`，comb 块为 `void TestHarness::eval_comb_<N>()`（N 从 0 连续），
  每个块在独立的 `TestHarness__comb_*.cpp` 中；入口可选旧式
  `if (!_pyc_comb_inputs_changed) { ... }` 守卫（guard 之后才计执行），当前 dev 已去掉该守卫、
  块体直接执行（publish 分支为 `PYC_UNLIKELY`）。两种形状都可解析。
- 叶输入为 `TestHarness.hpp` 里的 `pyc::cpp::Wire<W>` 成员；op 为函数体内的
  `pyc::cpp::Wire<W> pyc_... = ...;` 局部声明。解析器还会把 `const std::uint64_t _pyc_rf_idx = ...`
  这类辅助局部和 `static const Wire ... _pyc_rf[] = {&TestHarness::...}` 成员函数指针表展开到
  对应 op 的叶依赖里（用于 `pyc.indexed_select`）。叶快照通过 `Bits::word(i)` 读取，兼容当前
  `PYC_BITS_NARROW` 窄存储布局。
- driver 自动选择：`TestHarness.hpp` 声明 `void step();` 时用 `driver_probe.cpp`（当前 single-eval
  契约，按 `dut.step()` 推进一个完整周期）；否则用 `driver_probe_legacy.cpp`（旧
  eval/tick_sample/tick_commit 契约）。两者都针对 Rocket bench 的 `AXI4RAM*` 布局（直接写镜像、
  替换 halt 地址为 verdict stub）。换设计/换 benchmark 布局时需同步改 driver。

## 验证 / 已知基线

当前 dev@`1e3acaf7` Rocket TestHarness 快照（2026-12-30）：
- 静态：3,628 个 comb 块、40,890 个块体 op（35,470 计算 + 5,420 常量），23,149 个叶槽位；
  该任务快照未带最终 MLIR，故本次未统计设计总 op。
- 6 镜像 cycles 逐一匹配 result.json（291,955 / 414,167 / 1,710,082 / 820,237 / 183,859 / 72,334，
  全部 halt_ok）；48 个选中 cycle 合计/均值：实际执行 410,660 / 8,555 op/拍，理论有效
  281,018 / 5,855 op/拍，有效/实际 68.4%。
- 相对 dev@`3cdd75a9`：comb 块 5,985→3,628，块体 op 57,528→40,890（−28.9%），每拍实际执行
  12,385→8,555（−30.9%），理论有效 7,725→5,855（−24.2%），有效/执行 62.4%→68.4%。
  旧版基线详见 `logs/rocket-op-probe-rerun-20261222.md`。
