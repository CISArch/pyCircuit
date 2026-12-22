#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <cpp/pyc_bits.hpp>
#include "op_probe_meta.hpp"
namespace pyc_op_probe {
struct Event {
  std::uint32_t block;
  std::uint32_t first;
  std::uint32_t nwords;
  std::uint32_t pad;
  std::uint64_t mask[kMaskWords];
};
extern std::uint64_t *g_snap;
extern bool *g_seen;
extern bool g_selected;
extern bool g_cur_first;
extern std::uint32_t g_cur_block;
extern std::uint32_t g_cur_leaf_count;
extern std::uint64_t g_cur_mask[kMaskWords];
extern std::uint64_t g_cycle_exec_ops;
extern std::uint64_t g_cycle_exec_compute;
extern std::uint64_t g_cycle_block_execs;
extern std::uint64_t g_cycle_first_execs;
extern std::vector<Event> g_events;
void init(const char *cycles_csv, const char *out_path);
void set_cycle(long long cycle);
void cycle_end(long long cycle);
void finish();
inline void enter(std::uint32_t block) {
  g_cycle_exec_ops += kBlockOps[block];
  g_cycle_exec_compute += kBlockComputeOps[block];
  g_cycle_block_execs += 1u;
  bool first = !g_seen[block];
  g_seen[block] = true;
  g_cur_first = first;
  g_cur_block = block;
  if (g_selected) {
    g_cur_leaf_count = kBlockLeafCount[block];
    std::uint32_t nw = (g_cur_leaf_count + 63u) >> 6;
    for (std::uint32_t i = 0; i < nw; ++i) g_cur_mask[i] = 0ull;
    if (first) g_cycle_first_execs += 1u;
  }
}
template <unsigned W>
inline void leaf(std::uint32_t block, std::uint32_t idx, const pyc::cpp::Wire<W> &v) {
  (void)block;
  std::uint32_t slot = kBlockLeafBase[block] + idx;
  std::uint64_t *snap = g_snap + kLeafOff[slot];
  const std::uint64_t *cur = v.data();
  bool diff = g_cur_first;
  if (!diff) {
    for (std::uint32_t i = 0; i < pyc::cpp::Wire<W>::kWords; ++i) {
      if (snap[i] != cur[i]) { diff = true; break; }
    }
  }
  if (diff) {
    for (std::uint32_t i = 0; i < pyc::cpp::Wire<W>::kWords; ++i) snap[i] = cur[i];
    if (g_selected) g_cur_mask[idx >> 6] |= (std::uint64_t{1} << (idx & 63u));
  }
}
inline void end(std::uint32_t block) {
  if (!g_selected) return;
  Event e{};
  e.block = block;
  e.first = g_cur_first ? 1u : 0u;
  e.nwords = (g_cur_leaf_count + 63u) >> 6;
  for (std::uint32_t i = 0; i < e.nwords; ++i) e.mask[i] = g_cur_mask[i];
  g_events.push_back(e);
}
}  // namespace pyc_op_probe
