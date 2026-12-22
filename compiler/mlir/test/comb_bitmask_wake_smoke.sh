#!/usr/bin/env bash
# Bit-selective publish wake: partial-bit consumers skip wakes on unused-bit
# changes while full-bit and >64-bit consumers keep whole-value behavior.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
PYCC="${PYCC:-${ROOT}/.pycircuit_out/toolchain/build/bin/pycc}"
CXX="${CXX:-c++}"
INPUT="${ROOT}/compiler/mlir/test/Inputs/comb_bitmask_wake.mlir"
DRIVER="${ROOT}/compiler/mlir/test/Inputs/comb_bitmask_wake_driver.cpp"
OUT="${ROOT}/.pycircuit_out/gates/comb_bitmask_wake"

if [[ ! -x "${PYCC}" ]]; then
  echo "skip: pycc not built at ${PYCC}" >&2
  exit 0
fi

rm -rf "${OUT}"
mkdir -p "${OUT}"

common=(--logic-depth=256 --build-profile=dev-fast
        --inline-policy=off --hierarchy-policy=strict)
"${PYCC}" "${INPUT}" --emit=cpp --cpp-bitmask-wake \
  -o "${OUT}/plain.cpp" "${common[@]}"
cp "${OUT}/plain.cpp" "${OUT}/comb_bitmask_wake.cpp"

# The producer-to-partial-consumer marks are gated on the changed-bit mask;
# the 8-bit producer has 7 partial consumers, the 64-bit producer has 1, and
# the 80-bit producer stays on the whole-value mark.
test "$(grep -c '_pyc_diff' "${OUT}/plain.cpp")" -ge 2
test "$(grep -c '& _pyc_diff) != 0' "${OUT}/plain.cpp")" -eq 8
grep -q 'markWordUnchecked(0u, 0x48ull & _pyc_ch);' "${OUT}/plain.cpp"
grep -q 'markWordUnchecked(0u, 0x1000ull & _pyc_ch);' "${OUT}/plain.cpp"
grep -q '_pyc_comb_dirty.markWordUnchecked(0u, (pyc_comb_14 != pyc_concat_69) ? 0xC000ull : 0ull);' "${OUT}/plain.cpp"

python3 - "${OUT}/plain.cpp" "${OUT}/comb_bitmask_wake.cpp" <<'PY'
import re
import sys

text = open(sys.argv[1], encoding="utf-8").read()
markers = {
    "0xA5ull": "low",
    "0x3Cull": "high",
    "0x77ull": "full",
    "0x11ull": "bit0",
    "0x66ull": "add",
    "0x55ull": "mixed",
    "0xABull": "trunc",
    "0x22ull": "shift",
    "0x33ull": "prio",
    "0x88ull": "low64",
    "0x123456789ABCDEF0ull": "full64",
    "0x44ull": "low80",
    "0x70ull": "high80",
}
blocks = []
for m in re.finditer(r"  inline void eval_comb_(\d+)\(\) \{\n", text):
    start = m.end()
    end = text.find("\n  }\n", start)
    if end < 0:
        raise SystemExit("fail: unterminated eval_comb body")
    blocks.append((m.start(), start, end, m.group(1), text[start:end]))

inserts = []
counters = []
guard = "    if (!_pyc_comb_inputs_changed) return;\n"
for marker, name in markers.items():
    hits = [b for b in blocks if marker in b[4]]
    if len(hits) != 1:
        raise SystemExit(f"fail: marker {marker} matched {len(hits)} comb bodies")
    _, start, _, _, body = hits[0]
    at = body.find(guard)
    pos = start + at + len(guard) if at >= 0 else start
    inserts.append((pos, f"    ++_gate_{name}_hits;\n"))
    counters.append(name)
for pos, line in sorted(inserts, reverse=True):
    text = text[:pos] + line + text[pos:]
struct = "struct comb_bitmask_wake {\n"
if struct not in text:
    raise SystemExit("fail: generated struct missing")
decls = "".join(f"  inline static unsigned _gate_{name}_hits = 0;\n" for name in counters)
text = text.replace(struct, struct + decls, 1)
open(sys.argv[2], "w", encoding="utf-8").write(text)
PY

"${CXX}" -std=c++17 -O0 \
  -I"${OUT}" -I"${ROOT}/.pycircuit_out/toolchain/install/include" \
  "${DRIVER}" -o "${OUT}/run"
"${OUT}/run"
echo "ok: comb bitmask wake"
