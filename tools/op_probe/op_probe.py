#!/usr/bin/env python3
"""Per-cycle comb-op accounting for the generated Rocket TestHarness C++ model.

Subcommands: prepare, build, run, analyze, all.

Definitions:
  actual executed ops  = body ops of every eval_comb_N whose body ran (past guard)
                         in a selected cycle, counted per execution.
  theoretical effective ops (must-compute) = an executed op whose transitive leaf
                         inputs intersect the leaf inputs that changed since the
                         block body last ran.  Steady-state constants never count.
"""
import argparse
import collections
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import time

TOOL_DIR = Path(__file__).resolve().parent
DEFAULT_RUNTIME_SUBDIR = "runtime"
ID_RE = re.compile(r"\bpyc_[a-z_]+_\d+\b")
TOKEN_RE = re.compile(r"\b[A-Za-z_]\w*")


def log(msg):
    print(msg, flush=True)


def round_half_up(x):
    return int(math.floor(x + 0.5))


def default_cycles(total):
    mid = round_half_up(0.5 * total)
    vals = [1000, round_half_up(0.05 * total), round_half_up(0.25 * total),
            mid, mid + 1, mid + 2, round_half_up(0.75 * total), round_half_up(0.95 * total)]
    return [max(0, min(total - 1, v)) for v in vals]


def plan_to_tsv(rows):
    lines = []
    for r in rows:
        exp = "" if r.get("expected") is None else str(r["expected"])
        lines.append(f"{r['workload']}\t{','.join(str(c) for c in r['cycles'])}\t{exp}")
    return "\n".join(lines) + "\n"


def load_plan_file(path):
    p = Path(path)
    text = p.read_text()
    rows = []
    stripped = text.lstrip()
    if stripped.startswith("{") or stripped.startswith("["):
        data = json.loads(text)
        if isinstance(data, dict):
            for wl, val in data.items():
                if isinstance(val, dict):
                    cyc = val.get("cycles", [])
                    exp = val.get("expected", val.get("expected_cycles", val.get("simulated_cycles")))
                else:
                    cyc, exp = val, None
                rows.append({"workload": wl, "cycles": [int(x) for x in cyc], "expected": exp})
        else:
            for item in data:
                rows.append({"workload": item["workload"],
                             "cycles": [int(x) for x in item["cycles"]],
                             "expected": item.get("expected", item.get("expected_cycles"))})
        return rows
    for line in text.splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        parts = s.split()
        if len(parts) < 2:
            raise SystemExit(f"bad plan line: {line!r}")
        wl = parts[0]
        cyc = [int(x) for x in parts[1].split(",") if x != ""]
        exp = int(parts[2]) if len(parts) > 2 and parts[2] not in ("-", "") else None
        rows.append({"workload": wl, "cycles": cyc, "expected": exp})
    return rows


def plan_from_result_json(path, workloads=None):
    data = json.load(open(path))
    rows = []
    for r in data.get("rows", []):
        wl = r.get("variant") or r.get("case")
        total = r.get("simulated_cycles")
        if not wl or not total:
            continue
        if workloads and wl not in workloads:
            continue
        rows.append({"workload": wl, "cycles": default_cycles(int(total)), "expected": int(total)})
    if not rows:
        raise SystemExit(f"no rows with simulated_cycles in {path}")
    return rows


def match_brace(s, open_pos):
    depth = 0
    i = open_pos
    n = len(s)
    in_str = None
    in_line = False
    in_block = False
    while i < n:
        c = s[i]
        nxt = s[i + 1] if i + 1 < n else ""
        if in_line:
            if c == "\n":
                in_line = False
            i += 1
            continue
        if in_block:
            if c == "*" and nxt == "/":
                in_block = False
                i += 2
                continue
            i += 1
            continue
        if in_str:
            if c == "\\":
                i += 2
                continue
            if c == in_str:
                in_str = None
            i += 1
            continue
        if c == "/" and nxt == "/":
            in_line = True
            i += 2
            continue
        if c == "/" and nxt == "*":
            in_block = True
            i += 2
            continue
        if c in ("\"", "'"):
            in_str = c
            i += 1
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    raise RuntimeError("unbalanced braces")


def parse_model(cpp_dir, class_name="TestHarness"):
    cpp = Path(cpp_dir)
    hpp_path = cpp / f"{class_name}.hpp"
    if not hpp_path.exists():
        raise SystemExit(f"missing header: {hpp_path}")
    hpp = hpp_path.read_text(errors="replace")
    members = {}
    for m in re.finditer(r"pyc::cpp::Wire<(\d+)>\s+([A-Za-z_]\w*)\s*(?:\{\}|;|=)", hpp):
        members[m.group(2)] = int(m.group(1))
    comb_files = sorted(cpp.glob(f"{class_name}__comb_*.cpp"))
    if not comb_files:
        raise SystemExit(f"no {class_name}__comb_*.cpp in {cpp}")
    func_re = re.compile(rf"void\s+{re.escape(class_name)}::eval_comb_(\d+)\s*\(\)\s*\{{")
    guard_re = re.compile(r"if\s*\(\s*!(_pyc_comb_inputs_changed)\s*\)\s*\{")
    wire_decl_re = re.compile(r"^pyc::cpp::Wire<(\d+)>\s+([A-Za-z_]\w*)\s*=\s*(.*);$")
    table_re = re.compile(rf"^static\s+const\s+pyc::cpp::Wire<\d+>\s+{re.escape(class_name)}::\*\s*const\s+(\w+)\[\d+\]\s*=\s*\{{(.*)\}};$")
    helper_re = re.compile(r"^(?:static\s+)?(?:const\s+)?(?:std::uint(?:64|32|16|8)_t|std::size_t|unsigned(?:\s+long)?|long(?:\s+long)?|int|bool|auto)\s+(\w+)\s*=\s*(.*);$")
    publish_re = re.compile(r"^(pyc_comb_\d+)\s*=\s*(.*);$")
    funcs = {}
    injections = {}
    for path in comb_files:
        text = path.read_text(errors="replace")
        found_any = False
        for m in func_re.finditer(text):
            found_any = True
            idx = int(m.group(1))
            if idx in funcs:
                raise RuntimeError(f"duplicate eval_comb_{idx} in {path.name}")
            body_open = m.end() - 1
            body_close = match_brace(text, body_open)
            body = text[body_open + 1:body_close]
            gm = guard_re.search(text, body_open, body_close)
            if gm:
                gb = text.find("{", gm.start(), body_close)
                ge = match_brace(text, gb)
                insert_pos = ge + 1
            else:
                if "_pyc_comb_inputs_changed" in body:
                    raise RuntimeError(f"unrecognized guard form in block {idx}")
                insert_pos = body_open + 1
            funcs[idx] = body
            injections.setdefault(path.name, []).append((insert_pos, idx))
        if not found_any:
            log(f"warning: no eval_comb in {path.name}")
    if not funcs:
        raise SystemExit("no eval_comb functions found")
    nblocks = max(funcs) + 1
    if set(funcs) != set(range(nblocks)):
        raise SystemExit(f"non-contiguous eval_comb ids: {nblocks} blocks")
    blocks = {}
    unknown = collections.Counter()
    helper_count = 0
    for idx in range(nblocks):
        body = funcs[idx]
        local_mask = {}
        own_pub = {}
        helpers = {}
        leaves = []
        leaf_idx = {}
        ops = []
        masks = []

        def resolve(tok, stack=()):
            if tok in local_mask:
                return local_mask[tok]
            if tok in own_pub:
                if tok in stack:
                    raise RuntimeError(f"publish cycle at {tok}")
                mask = 0
                for t in own_pub[tok]:
                    v = resolve(t, stack + (tok,))
                    mask |= 0 if v is None else v
                return mask
            if tok in helpers:
                if tok in stack:
                    raise RuntimeError(f"helper cycle at {tok}")
                mask = 0
                for t in helpers[tok]:
                    v = resolve(t, stack + (tok,))
                    mask |= 0 if v is None else v
                return mask
            if tok in members:
                if tok.startswith("pyc_constant_"):
                    return 0
                if tok not in leaf_idx:
                    leaf_idx[tok] = len(leaves)
                    leaves.append([tok, members[tok]])
                return 1 << leaf_idx[tok]
            unknown[tok] += 1
            return None

        def tokens_of(expr):
            out = []
            for tok in TOKEN_RE.findall(expr):
                if ID_RE.fullmatch(tok) or tok in helpers:
                    out.append(tok)
            return out

        for raw in body.splitlines():
            st = raw.strip()
            if not st or st.startswith("//") or st.startswith("/*"):
                continue
            mt = table_re.match(st)
            if mt:
                helpers[mt.group(1)] = re.findall(rf"&{re.escape(class_name)}::(\w+)", mt.group(2))
                helper_count += 1
                continue
            md = wire_decl_re.match(st)
            if md:
                w = int(md.group(1))
                name = md.group(2)
                expr = md.group(3)
                mask = 0
                for tok in tokens_of(expr):
                    v = resolve(tok)
                    if v is None:
                        raise RuntimeError(f"block {idx} op {name}: unresolved token {tok}")
                    mask |= v
                ops.append([name, w])
                masks.append(mask)
                local_mask[name] = mask
                continue
            mh = helper_re.match(st)
            if mh and not st.startswith("pyc::"):
                helpers[mh.group(1)] = tokens_of(mh.group(2))
                helper_count += 1
                continue
            mp = publish_re.match(st)
            if mp:
                own_pub[mp.group(1)] = tokens_of(mp.group(2))
                continue
        if not ops:
            log(f"warning: block {idx} has no Wire ops")
        blocks[str(idx)] = {"ops": ops, "leafmask": masks, "leaves": leaves}
    if unknown:
        raise RuntimeError(f"unknown identifiers referenced by ops: {unknown.most_common(10)}")
    model = {
        "class_name": class_name,
        "cpp_dir": str(cpp.resolve()),
        "blocks": blocks,
        "meta": {
            "num_blocks": nblocks,
            "total_ops": sum(len(b["ops"]) for b in blocks.values()),
            "compute_ops": sum(1 for b in blocks.values() for nm, _w in b["ops"] if not nm.startswith("pyc_constant_")),
            "const_ops": sum(1 for b in blocks.values() for nm, _w in b["ops"] if nm.startswith("pyc_constant_")),
            "leaf_slots": sum(len(b["leaves"]) for b in blocks.values()),
            "max_leaves": max(len(b["leaves"]) for b in blocks.values()),
            "helpers": helper_count,
            "comb_files": [p.name for p in comb_files],
        },
    }
    return model, injections


def parse_ir(ir_path):
    comb_blocks = 0
    inside = 0
    state = 0
    outside = 0
    inside_types = collections.Counter()
    outside_types = collections.Counter()
    wrapper_ops = 0
    body_yield = 0
    op_re = re.compile(r"^\s*(?:%[^=]+=\s*)?(?:\"([^\"]+)\"|([A-Za-z_][A-Za-z0-9_.]*))")
    with open(ir_path, errors="replace") as f:
        for raw in f:
            line = raw.rstrip("\n")
            s = line.strip()
            if state == 0:
                if " = pyc.comb(" in line or s.startswith("pyc.comb("):
                    comb_blocks += 1
                    if line.rstrip().endswith("{"):
                        state = 1
                    continue
                m = op_re.match(s)
                if m:
                    name = m.group(1) or m.group(2)
                    if name in ("module", "func.func"):
                        wrapper_ops += 1
                    elif name:
                        outside += 1
                        outside_types[name] += 1
            else:
                if s == "}" or s.startswith("}"):
                    state = 0
                    continue
                if s.startswith("^bb0"):
                    continue
                if s.startswith("pyc.yield"):
                    body_yield += 1
                    inside_types["pyc.yield"] += 1
                    continue
                m = op_re.match(s)
                if m:
                    name = m.group(1) or m.group(2)
                    if name:
                        inside += 1
                        inside_types[name] += 1
    return {
        "path": str(Path(ir_path).resolve()),
        "comb_blocks": comb_blocks,
        "comb_body_ops": inside,
        "comb_yield_ops": body_yield,
        "outside_ops": outside,
        "wrapper_ops": wrapper_ops,
        "total_ops": inside + outside + comb_blocks + body_yield + wrapper_ops,
        "comb_types": dict(inside_types),
        "outside_types": dict(outside_types),
    }


def generate_sources(work, model, injections):
    src = work / "src"
    if src.exists():
        shutil.rmtree(src)
    src.mkdir(parents=True)
    cpp = Path(model["cpp_dir"])
    class_name = model["class_name"]
    for p in sorted(cpp.iterdir()):
        if not p.is_file():
            continue
        if p.name in injections:
            text = p.read_text(errors="replace")
            edits = []
            blocks = model["blocks"]
            for insert_pos, idx in sorted(injections[p.name]):
                b = blocks[str(idx)]
                code = ["", f"    pyc_op_probe::enter({idx}u);"]
                for leaf_i, (leaf_name, _w) in enumerate(b["leaves"]):
                    code.append(f"    pyc_op_probe::leaf({idx}u, {leaf_i}u, {leaf_name});")
                code.append(f"    pyc_op_probe::end({idx}u);")
                edits.append((insert_pos, "\n".join(code) + "\n"))
            out = []
            last = 0
            for pos, code in edits:
                out.append(text[last:pos])
                out.append(code)
                last = pos
            out.append(text[last:])
            txt = "".join(out)
            inc = f'#include "{class_name}.hpp"'
            if inc not in txt:
                raise RuntimeError(f"include line not found in {p.name}")
            txt = txt.replace(inc, inc + '\n#include "op_probe.hpp"', 1)
            (src / p.name).write_text(txt)
        else:
            shutil.copy2(p, src / p.name)
    header_text = (cpp / f"{class_name}.hpp").read_text(errors="replace")
    driver_name = "driver_probe.cpp" if re.search(r"void\s+step\s*\(\s*\)\s*;", header_text) else "driver_probe_legacy.cpp"
    for name in ("op_probe.hpp", "op_probe.cpp"):
        shutil.copy2(TOOL_DIR / name, src / name)
    shutil.copy2(TOOL_DIR / driver_name, src / "driver_probe.cpp")
    nblocks = model["meta"]["num_blocks"]
    block_ops = []
    block_comp = []
    leaf_counts = []
    leaf_base = []
    leaf_off = []
    slots = 0
    words = 0
    for i in range(nblocks):
        b = model["blocks"][str(i)]
        block_ops.append(len(b["ops"]))
        block_comp.append(sum(1 for nm, _w in b["ops"] if not nm.startswith("pyc_constant_")))
        leaf_counts.append(len(b["leaves"]))
        leaf_base.append(slots)
        for _nm, w in b["leaves"]:
            nw = (w + 63) // 64
            leaf_off.append(words)
            words += nw
            slots += 1
    leaf_base.append(slots)
    leaf_off.append(words)
    max_leaves = max(leaf_counts) if leaf_counts else 0
    mask_words = max(1, (max_leaves + 63) // 64)
    h = [
        "#pragma once",
        "#include <cstdint>",
        "namespace pyc_op_probe {",
        f"constexpr std::uint32_t kNumBlocks = {nblocks}u;",
        f"constexpr std::uint32_t kNumLeafSlots = {slots}u;",
        f"constexpr std::uint32_t kSnapshotWords = {words}u;",
        f"constexpr std::uint32_t kMaxLeaves = {max_leaves}u;",
        f"constexpr std::uint32_t kMaskWords = {mask_words}u;",
        "extern const std::uint32_t kBlockOps[kNumBlocks];",
        "extern const std::uint32_t kBlockComputeOps[kNumBlocks];",
        "extern const std::uint32_t kBlockLeafCount[kNumBlocks];",
        "extern const std::uint32_t kBlockLeafBase[kNumBlocks + 1u];",
        "extern const std::uint32_t kLeafOff[kNumLeafSlots + 1u];",
        "}  // namespace pyc_op_probe",
    ]
    (src / "op_probe_meta.hpp").write_text("\n".join(h) + "\n")

    def fmt(name, vals):
        out = [f"const std::uint32_t {name}[{len(vals)}] = {{"]
        row = []
        for v in vals:
            row.append(str(v))
            if len(row) == 32:
                out.append("  " + ", ".join(row) + ",")
                row = []
        if row:
            out.append("  " + ", ".join(row) + ",")
        out.append("};")
        return "\n".join(out)

    c = ['#include "op_probe_meta.hpp"', "namespace pyc_op_probe {",
         fmt("kBlockOps", block_ops), fmt("kBlockComputeOps", block_comp),
         fmt("kBlockLeafCount", leaf_counts), fmt("kBlockLeafBase", leaf_base),
         fmt("kLeafOff", leaf_off), "}  // namespace pyc_op_probe"]
    (src / "op_probe_meta.cpp").write_text("\n".join(c) + "\n")
    return {"slots": slots, "snapshot_words": words, "mask_words": mask_words}


def load_config(work):
    return json.loads((work / "config.json").read_text())


def build_script_text(work, runtime_dir, docker, gxx, jobs):
    root = "/out" if docker else str(work)
    rt = "/rt" if docker else str(runtime_dir)
    lines = [
        "#!/bin/bash",
        "set -euo pipefail",
        f"cd {root}",
        "rm -rf obj",
        "mkdir -p obj",
        f'BASE_FLAGS="-std=c++20 -DNDEBUG -I{root}/src -I{rt} -I{rt}/cpp"',
        "compile_one() {",
        '  local src="$1" out="$2" opt="$3"',
        '  local t0=$(date +%s)',
        f'  {gxx} $BASE_FLAGS $opt -c "$src" -o "$out" || exit 1',
        '  echo "COMPILED $(basename "$src") $(( $(date +%s) - t0 ))s"',
        "}",
        "export -f compile_one",
        "export BASE_FLAGS",
        "rm -f /tmp/op_probe_list.txt",
        'printf "%s\\n" "driver_probe.cpp -O0" "op_probe.cpp -O3" "op_probe_meta.cpp -O3" > /tmp/op_probe_list.txt',
        f'ls {root}/src/TestHarness__*.cpp | sed "s#^{root}/src/##" | while read f; do echo "$f -O3"; done >> /tmp/op_probe_list.txt',
        f'{gxx} $BASE_FLAGS -O3 -c {rt}/cpp/pyc_runtime.cpp -o obj/pyc_runtime.cpp.o',
        f'xargs -P {jobs} -n2 bash -c \'compile_one "src/$1" "obj/$1.o" "$2"\' _ < /tmp/op_probe_list.txt',
        f'{gxx} obj/*.o -pthread -o driver_probe',
        "echo BUILD_OK",
        "ls -l driver_probe",
    ]
    return "\n".join(lines) + "\n"


def do_prepare(args):
    work = Path(args.work_dir).resolve()
    work.mkdir(parents=True, exist_ok=True)
    cpp_dir = Path(args.cpp_dir).resolve()
    runtime = Path(args.runtime_dir).resolve() if args.runtime_dir else (TOOL_DIR.parent.parent / DEFAULT_RUNTIME_SUBDIR).resolve()
    if not (runtime / "cpp" / "pyc_bits.hpp").exists() and (runtime / DEFAULT_RUNTIME_SUBDIR / "cpp" / "pyc_bits.hpp").exists():
        runtime = runtime / DEFAULT_RUNTIME_SUBDIR
    if not (runtime / "cpp" / "pyc_bits.hpp").exists():
        raise SystemExit(f"runtime root does not contain cpp/pyc_bits.hpp: {runtime}")
    model, injections = parse_model(str(cpp_dir))
    meta = model["meta"]
    log(f"parsed {meta['num_blocks']} comb blocks, {meta['total_ops']} body ops "
        f"({meta['compute_ops']} compute + {meta['const_ops']} const), {meta['leaf_slots']} leaf slots")
    if args.ir:
        ir = parse_ir(args.ir)
        model["ir"] = ir
        log(f"IR: total={ir['total_ops']} comb_blocks={ir['comb_blocks']} comb_body_ops={ir['comb_body_ops']} "
            f"outside={ir['outside_ops']} yield={ir['comb_yield_ops']}")
        if ir["comb_blocks"] != meta["num_blocks"] or ir["comb_body_ops"] != meta["total_ops"]:
            log(f"warning: IR/C++ comb counts differ: IR blocks={ir['comb_blocks']} body={ir['comb_body_ops']}, "
                f"C++ blocks={meta['num_blocks']} body={meta['total_ops']}")
    (work / "model.json").write_text(json.dumps(model))
    gen = generate_sources(work, model, injections)
    log(f"instrumented sources written to {work / 'src'} ({gen['slots']} leaf slots, {gen['snapshot_words']} snapshot words)")
    if args.plan:
        rows = load_plan_file(args.plan)
    elif args.result_json:
        wl_filter = set(args.workloads.split(",")) if args.workloads else None
        rows = plan_from_result_json(args.result_json, wl_filter)
    else:
        raise SystemExit("prepare needs --plan or --result-json")
    if args.workloads and args.plan:
        wl_filter = set(args.workloads.split(","))
        rows = [r for r in rows if r["workload"] in wl_filter]
    (work / "plan.tsv").write_text(plan_to_tsv(rows))
    images_dir = str(Path(args.images_dir).resolve()) if args.images_dir else None
    config = {
        "tool_dir": str(TOOL_DIR),
        "work_dir": str(work),
        "cpp_dir": str(cpp_dir),
        "runtime_dir": str(runtime),
        "ir": str(Path(args.ir).resolve()) if args.ir else None,
        "images_dir": images_dir,
        "max_cycles": args.max_cycles,
        "docker_image": args.docker_image,
        "gxx": args.gxx,
        "jobs": args.jobs,
        "class_name": model["class_name"],
    }
    (work / "config.json").write_text(json.dumps(config, indent=1))
    log(f"plan: {len(rows)} workload(s); work dir: {work}")


def do_build(args):
    work = Path(args.work_dir).resolve()
    cfg = load_config(work)
    runtime = Path(args.runtime_dir).resolve() if args.runtime_dir else Path(cfg["runtime_dir"])
    image = args.docker_image if args.docker_image is not None else cfg.get("docker_image")
    gxx = args.gxx if args.gxx is not None else (cfg.get("gxx") or "g++")
    jobs = args.jobs if args.jobs is not None else (cfg.get("jobs") or max(1, min(12, os.cpu_count() or 4)))
    docker = bool(image)
    script = build_script_text(work, runtime, docker, gxx, jobs)
    (work / "build.sh").write_text(script)
    log_path = work / "logs" / "build.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    cmd = ["bash", str(work / "build.sh")]
    if docker:
        cmd = ["docker", "run", "--rm", "-v", f"{work}:/out", "-v", f"{runtime}:/rt:ro", image, "bash", "/out/build.sh"]
    log(f"build: {'docker ' + image if docker else 'local ' + gxx} (jobs={jobs}) -> {log_path}")
    t0 = time.time()
    with open(log_path, "w") as lf:
        rc = subprocess.call(cmd, stdout=lf, stderr=subprocess.STDOUT)
    log(f"build exit={rc} in {time.time()-t0:.0f}s")
    if rc != 0:
        tail = "\n".join(log_path.read_text(errors="replace").splitlines()[-30:])
        raise SystemExit(f"build failed:\n{tail}")
    if not (work / "driver_probe").exists():
        raise SystemExit("build finished but driver_probe missing")
    cfg["docker_image"] = image
    cfg["gxx"] = gxx
    cfg["jobs"] = jobs
    cfg["runtime_dir"] = str(runtime)
    (work / "config.json").write_text(json.dumps(cfg, indent=1))


def do_run(args):
    work = Path(args.work_dir).resolve()
    cfg = load_config(work)
    images = str(Path(args.images_dir).resolve()) if args.images_dir else cfg.get("images_dir")
    if not images:
        raise SystemExit("run needs --images-dir (or pass it at prepare)")
    images_path = Path(images)
    rows = load_plan_file(work / "plan.tsv")
    if args.plan:
        rows = load_plan_file(args.plan)
        (work / "plan.tsv").write_text(plan_to_tsv(rows))
    max_cycles = args.max_cycles or cfg.get("max_cycles", 4000000)
    image = args.docker_image if args.docker_image is not None else cfg.get("docker_image")
    docker = bool(image)
    work_root = "/out" if docker else str(work)
    img_root = "/imgs" if docker else str(images_path)
    lines = [
        "#!/bin/bash",
        "set -u",
        f"cd {work_root}",
        "mkdir -p data logs",
        "rm -f logs/run_status.txt",
        "run_one() {",
        '  local wl="$1" cyc="$2" exp="$3"',
        "  local t0=$(date +%s)",
        '  PYC_OP_CYCLES="$cyc" PYC_OP_OUT="' + work_root + '/data/$wl.probe" ' + work_root + '/driver_probe "' + img_root + '/$wl.img" ' + str(int(max_cycles)) + ' "$wl" > "' + work_root + '/logs/$wl.log" 2>&1',
        "  local rc=$?",
        '  echo "$wl|$rc|$(( $(date +%s) - t0 ))|$exp" >> logs/run_status.txt',
        "}",
        "while IFS=$'\\t' read -r wl cyc exp; do",
        '  [ -z "$wl" ] && continue',
        '  run_one "$wl" "$cyc" "$exp" &',
        "done < plan.tsv",
        "wait",
        "cat logs/run_status.txt",
    ]
    (work / "run.sh").write_text("\n".join(lines) + "\n")
    cmd = ["bash", str(work / "run.sh")]
    if docker:
        cmd = ["docker", "run", "--rm", "-v", f"{work}:/out", "-v", f"{images_path}:/imgs:ro", image, "bash", "/out/run.sh"]
    log(f"run: {len(rows)} workload(s) -> {work / 'logs'}")
    t0 = time.time()
    subprocess.call(cmd)
    log(f"run finished in {time.time()-t0:.0f}s")
    results = {}
    bad = []
    for r in rows:
        wl = r["workload"]
        p = work / "logs" / f"{wl}.log"
        text = p.read_text(errors="replace") if p.exists() else ""
        m = re.search(r"RESULT (\{.*\})", text)
        if not m:
            bad.append(f"{wl}: no RESULT line")
            continue
        res = json.loads(m.group(1))
        results[wl] = res
        if res.get("verdict") != "halt_ok":
            bad.append(f"{wl}: verdict={res.get('verdict')}")
        if r.get("expected") is not None and res.get("cycles") != r["expected"]:
            bad.append(f"{wl}: cycles={res.get('cycles')} expected={r['expected']}")
    (work / "run_result.json").write_text(json.dumps(results, indent=1))
    if bad:
        raise SystemExit("run validation failed: " + "; ".join(bad))
    for wl, res in results.items():
        log(f"  {wl}: cycles={res.get('cycles')} verdict={res.get('verdict')} seconds={res.get('seconds')}")


def parse_hexmask(s, nwords):
    if nwords == 0:
        return 0
    if len(s) != nwords * 16:
        raise ValueError((len(s), nwords))
    val = 0
    for i in range(nwords):
        val |= int(s[i * 16:(i + 1) * 16], 16) << (64 * i)
    return val


def parse_probe(path):
    cycles = {}
    cur = None
    for line in open(path, errors="replace"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        p = line.split()
        if p[0] == "CYCLE":
            cur = {"cycle": int(p[1]), "exec_ops": int(p[2]), "exec_comp": int(p[3]),
                   "block_execs": int(p[4]), "first_execs": int(p[5]), "n_events": int(p[6]), "events": []}
            cycles[cur["cycle"]] = cur
        elif p[0] == "EV":
            cur["events"].append((int(p[1]), int(p[2]), parse_hexmask(p[4] if len(p) > 4 else "", int(p[3]))))
        else:
            raise ValueError(f"bad probe line: {line[:80]}")
    return cycles


def op_type(name):
    return re.sub(r"_\d+$", "", name)


def analyze_cycle(model, c):
    blocks = model["blocks"]
    events = c["events"]
    if len(events) != c["n_events"]:
        raise ValueError("event count mismatch")
    sum_ops = 0
    sum_comp = 0
    eff_all = 0
    eff_by_type = collections.Counter()
    distinct = set()
    zero = 0
    first_events = 0
    changed_leaves = 0
    for b, first, mask in events:
        distinct.add(b)
        changed_leaves += mask.bit_count()
        blk = blocks[str(b)]
        ops = blk["ops"]
        masks = blk["leafmask"]
        sum_ops += len(ops)
        sum_comp += sum(1 for nm, _w in ops if not nm.startswith("pyc_constant_"))
        if first:
            first_events += 1
            eff_all += len(ops)
            for nm, _w in ops:
                eff_by_type[op_type(nm)] += 1
        else:
            cnt = 0
            for (nm, _w), m in zip(ops, masks):
                if m & mask:
                    cnt += 1
                    eff_by_type[op_type(nm)] += 1
            eff_all += cnt
        if first == 0 and mask == 0:
            zero += 1
    return {
        "cycle": c["cycle"], "exec_ops": c["exec_ops"], "exec_comp": c["exec_comp"],
        "sum_events_ops": sum_ops, "sum_events_comp": sum_comp,
        "eff_ops": eff_all, "eff_comp": eff_all,
        "block_execs": len(events), "distinct_blocks": len(distinct),
        "distinct_ops": sum(len(blocks[str(b)]["ops"]) for b in distinct),
        "distinct_comp": sum(sum(1 for nm, _w in blocks[str(b)]["ops"] if not nm.startswith("pyc_constant_")) for b in distinct),
        "zero_changed_execs": zero, "first_events": first_events,
        "changed_leaves_total": changed_leaves,
        "eff_by_type": dict(eff_by_type),
    }


def make_summary(model, rows, analysis, work):
    blocks = model["blocks"]
    block_ops = {int(k): len(v["ops"]) for k, v in blocks.items()}
    block_comp = {int(k): sum(1 for nm, _w in v["ops"] if not nm.startswith("pyc_constant_")) for k, v in blocks.items()}
    per = {}
    for row in rows:
        wl = row["workload"]
        rs = analysis[wl]
        def mean(k):
            return sum(r[k] for r in rs) / len(rs)
        steady = [r for r in rs if r["cycle"] != 1000]
        per[wl] = {
            "n": len(rs), "cycles": [r["cycle"] for r in rs],
            "exec_mean": mean("exec_ops"), "exec_min": min(r["exec_ops"] for r in rs), "exec_max": max(r["exec_ops"] for r in rs),
            "comp_mean": mean("exec_comp"), "comp_min": min(r["exec_comp"] for r in rs), "comp_max": max(r["exec_comp"] for r in rs),
            "eff_mean": mean("eff_ops"), "eff_min": min(r["eff_ops"] for r in rs), "eff_max": max(r["eff_ops"] for r in rs),
            "eff_comp_mean": mean("eff_comp"),
            "ratio_sum": sum(r["eff_ops"] for r in rs) / max(1, sum(r["exec_ops"] for r in rs)),
            "ratio_comp": sum(r["eff_comp"] for r in rs) / max(1, sum(r["exec_comp"] for r in rs)),
            "steady_exec_mean": sum(r["exec_ops"] for r in steady) / max(1, len(steady)),
            "steady_eff_mean": sum(r["eff_ops"] for r in steady) / max(1, len(steady)),
            "distinct_ops_mean": mean("distinct_ops"),
            "blocks_mean": mean("block_execs"), "distinct_blocks_mean": mean("distinct_blocks"),
            "zero_changed_sum": sum(r["zero_changed_execs"] for r in rs),
            "first_sum": sum(r["first_events"] for r in rs),
        }
    b_exec = collections.Counter()
    b_ev = collections.Counter()
    b_eff = collections.Counter()
    b_ev_comp = collections.Counter()
    b_eff_comp = collections.Counter()
    type_exec = collections.Counter()
    type_eff = collections.Counter()
    for row in rows:
        wl = row["workload"]
        cyc_data = parse_probe(work / "data" / f"{wl}.probe")
        for cyc in row["cycles"]:
            for b, first, mask in cyc_data[cyc]["events"]:
                blk = blocks[str(b)]
                b_exec[b] += 1
                b_ev[b] += len(blk["ops"])
                b_ev_comp[b] += block_comp[b]
                if first:
                    b_eff[b] += len(blk["ops"])
                    b_eff_comp[b] += block_comp[b]
                else:
                    cnt = 0
                    for _op, m in zip(blk["ops"], blk["leafmask"]):
                        if m & mask:
                            cnt += 1
                    b_eff[b] += cnt
                    b_eff_comp[b] += cnt
                for (nm, _w), m in zip(blk["ops"], blk["leafmask"]):
                    typ = op_type(nm)
                    type_exec[typ] += 1
                    if first or (m & mask):
                        type_eff[typ] += 1
    waste = sorted(((b_ev[b] - b_eff[b], b) for b in b_ev), reverse=True)
    top_waste = [{"block": b, "execs": b_exec[b], "exec_ops": b_ev[b], "eff_ops": b_eff[b],
                  "waste": b_ev[b] - b_eff[b], "ops": block_ops[b]} for _w, b in waste[:20]]
    top_exec = [{"block": b, "execs": b_exec[b], "exec_ops": b_ev[b], "eff_ops": b_eff[b],
                 "ratio": b_eff[b] / max(1, b_ev[b]), "ops": block_ops[b]}
                for b in sorted(b_ev, key=lambda x: -b_ev[x])[:15]]
    tot_exec = sum(b_ev.values())
    tot_eff = sum(b_eff.values())
    return {
        "meta": model["meta"], "ir": model.get("ir"),
        "per_workload": per, "top_blocks_waste": top_waste, "top_blocks_exec": top_exec,
        "type_breakdown": {k: [type_exec[k], type_eff[k]] for k in type_exec},
        "totals": {"exec_ops": tot_exec, "eff_ops": tot_eff,
                   "exec_comp": sum(b_ev_comp.values()), "eff_comp": sum(b_eff_comp.values()),
                   "waste": tot_exec - tot_eff},
    }


def render_workload_table(summary):
    lines = ["| 负载 | 实际执行 op/拍 均值 [范围] | 其中计算 op | 理论有效 op/拍 均值 [范围] | 有效/实际 |",
             "|---|---:|---:|---:|---:|"]
    for wl, s in summary["per_workload"].items():
        lines.append(f"| {wl} | {s['exec_mean']:.0f} [{s['exec_min']}–{s['exec_max']}] | {s['comp_mean']:.0f} | "
                     f"{s['eff_mean']:.0f} [{s['eff_min']}–{s['eff_max']}] | {s['ratio_sum']:.1%} |")
    return "\n".join(lines)


def render_report(model, cfg, rows, analysis, summary):
    meta = model["meta"]
    out = []
    out.append("# Rocket comb op accounting report")
    out.append("")
    out.append(f"- CPP source: {cfg['cpp_dir']}")
    if cfg.get("ir"):
        out.append(f"- IR: {cfg['ir']}")
    out.append(f"- Workloads: {len(rows)}; selected cycles: {sum(len(r['cycles']) for r in rows)}")
    out.append("")
    out.append("## 口径")
    out.append("")
    out.append("- **实际执行 ops**：选中 driver cycle 内真正穿过入口 guard 并执行函数体的 eval_comb_N 块体 op 逐次累加；同一块一拍多跑重复计。")
    out.append("- **理论有效 ops（must-compute）**：某 op 的传递叶输入锥与「该块上次执行以来发生变化的叶输入集合」相交，则必须重算；稳态常量 op 不计；首次执行整块计有效。")
    out.append("- 不计 scheduler、guard 比较、publish/脏位记账、state/tick 更新。")
    out.append("")
    out.append("## 静态盘点")
    out.append("")
    out.append("| 项 | 数量 |")
    out.append("|---|---:|")
    out.append(f"| comb 块（eval_comb_N） | {meta['num_blocks']} |")
    out.append(f"| comb 块体 op（不含 yield） | {meta['total_ops']} |")
    out.append(f"| ├ 非常量计算 op | {meta['compute_ops']} |")
    out.append(f"| └ 常量 op | {meta['const_ops']} |")
    out.append(f"| 叶输入槽位 | {meta['leaf_slots']} |")
    if model.get("ir"):
        ir = model["ir"]
        out.append(f"| IR comb 块 | {ir['comb_blocks']} |")
        out.append(f"| IR comb 块体 op | {ir['comb_body_ops']} |")
        out.append(f"| IR yield op | {ir['comb_yield_ops']} |")
        out.append(f"| IR 非 comb op | {ir['outside_ops']} |")
        out.append(f"| IR module/func 包装 | {ir.get('wrapper_ops', 0)} |")
        out.append(f"| IR 总 op | {ir['total_ops']} |")
    out.append("")
    out.append("## 逐拍结果")
    out.append("")
    out.append("| 负载 | cycle | 实际执行 ops | 计算 ops | 理论有效 ops | 有效/实际 | 去重 ops | 块执行次数 | 变化叶=0 的执行 |")
    out.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    for row in rows:
        for r in analysis[row["workload"]]:
            out.append(f"| {row['workload']} | {r['cycle']} | {r['exec_ops']} | {r['exec_comp']} | {r['eff_ops']} | "
                       f"{r['eff_ops']/max(1,r['exec_ops']):.1%} | {r['distinct_ops']} | {r['block_execs']} | {r['zero_changed_execs']} |")
    out.append("")
    out.append("## 按负载汇总")
    out.append("")
    out.append(render_workload_table(summary))
    out.append("")
    tot = summary["totals"]
    out.append(f"合计 selected cycles：实际执行 {tot['exec_ops']} op，理论有效 {tot['eff_ops']} op，有效/实际 {tot['eff_ops']/max(1,tot['exec_ops']):.1%}；"
               f"其中计算 op 实际 {tot['exec_comp']}、有效 {tot['eff_comp']}。")
    out.append("")
    out.append("## 浪费最大的块（exec - effective）")
    out.append("")
    out.append("| 块 | 静态 ops | 执行次数 | 实际执行 | 理论有效 | 有效/实际 | 浪费 |")
    out.append("|---|---:|---:|---:|---:|---:|---:|")
    for x in summary["top_blocks_waste"][:20]:
        out.append(f"| eval_comb_{x['block']} | {x['ops']} | {x['execs']} | {x['exec_ops']} | {x['eff_ops']} | "
                   f"{x['eff_ops']/max(1,x['exec_ops']):.1%} | {x['waste']} |")
    out.append("")
    out.append("## 按 op 类型")
    out.append("")
    out.append("| 类型 | 实际执行 | 理论有效 | 有效/实际 |")
    out.append("|---|---:|---:|---:|")
    for typ, (ex, ef) in sorted(summary["type_breakdown"].items(), key=lambda kv: -kv[1][0])[:25]:
        out.append(f"| {typ} | {ex:,} | {ef:,} | {ef/max(1,ex):.1%} |")
    out.append("")
    return "\n".join(out) + "\n"


def do_analyze(args):
    work = Path(args.work_dir).resolve()
    cfg = load_config(work)
    model = json.loads((work / "model.json").read_text())
    rows = load_plan_file(work / "plan.tsv")
    analysis = {}
    for row in rows:
        wl = row["workload"]
        probe = work / "data" / f"{wl}.probe"
        if not probe.exists():
            raise SystemExit(f"missing probe file: {probe}")
        cyc_data = parse_probe(probe)
        out = []
        for cyc in row["cycles"]:
            if cyc not in cyc_data:
                raise SystemExit(f"missing cycle {cyc} in {probe}")
            r = analyze_cycle(model, cyc_data[cyc])
            if r["sum_events_ops"] != r["exec_ops"] or r["sum_events_comp"] != r["exec_comp"]:
                raise SystemExit(f"probe counters mismatch in {wl} cycle {cyc}")
            out.append(r)
        analysis[wl] = out
        log(f"{wl}: {len(out)} cycle(s), exec mean {sum(x['exec_ops'] for x in out)/len(out):.0f}, "
            f"eff mean {sum(x['eff_ops'] for x in out)/len(out):.0f}")
    (work / "analysis.json").write_text(json.dumps(analysis, indent=1))
    summary = make_summary(model, rows, analysis, work)
    (work / "summary.json").write_text(json.dumps(summary, indent=1))
    report = render_report(model, cfg, rows, analysis, summary)
    (work / "report.md").write_text(report)
    log(f"wrote {work / 'report.md'}")
    if args.print_summary:
        print(render_workload_table(summary))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p, prepare=False):
        p.add_argument("--work-dir", required=True)
        p.add_argument("--docker-image", default=None)
        p.add_argument("--gxx", default=None)
        p.add_argument("--jobs", type=int, default=None)
        if prepare:
            p.add_argument("--cpp-dir", required=True)
            p.add_argument("--runtime-dir", default=None)
            p.add_argument("--images-dir", default=None)
            p.add_argument("--ir", default=None)
            p.add_argument("--plan", default=None)
            p.add_argument("--result-json", default=None)
            p.add_argument("--workloads", default=None)
            p.add_argument("--max-cycles", type=int, default=4000000)

    p = sub.add_parser("prepare")
    common(p, True)
    p = sub.add_parser("build")
    common(p)
    p.add_argument("--runtime-dir", default=None)
    p = sub.add_parser("run")
    common(p)
    p.add_argument("--images-dir", default=None)
    p.add_argument("--plan", default=None)
    p.add_argument("--max-cycles", type=int, default=None)
    p = sub.add_parser("analyze")
    common(p)
    p.add_argument("--print-summary", action="store_true")
    p = sub.add_parser("all")
    common(p, True)
    p.add_argument("--print-summary", action="store_true")
    args = ap.parse_args()
    if args.cmd in ("prepare", "all"):
        do_prepare(args)
    if args.cmd in ("build", "all"):
        do_build(args)
    if args.cmd in ("run", "all"):
        do_run(args)
    if args.cmd in ("analyze", "all"):
        do_analyze(args)


if __name__ == "__main__":
    main()
