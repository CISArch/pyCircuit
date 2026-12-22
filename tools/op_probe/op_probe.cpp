#include "op_probe.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
namespace pyc_op_probe {
std::uint64_t *g_snap = nullptr;
bool *g_seen = nullptr;
bool g_selected = false;
bool g_cur_first = false;
std::uint32_t g_cur_block = 0;
std::uint32_t g_cur_leaf_count = 0;
std::uint64_t g_cur_mask[kMaskWords] = {};
std::uint64_t g_cycle_exec_ops = 0;
std::uint64_t g_cycle_exec_compute = 0;
std::uint64_t g_cycle_block_execs = 0;
std::uint64_t g_cycle_first_execs = 0;
std::vector<Event> g_events;
namespace {
std::vector<long long> g_cycles;
std::ofstream g_out;
bool g_inited = false;
}  // namespace
void init(const char *cycles_csv, const char *out_path) {
  if (g_inited) return;
  g_inited = true;
  g_snap = static_cast<std::uint64_t *>(std::calloc(kSnapshotWords ? kSnapshotWords : 1u, sizeof(std::uint64_t)));
  g_seen = static_cast<bool *>(std::calloc(kNumBlocks, sizeof(bool)));
  if (cycles_csv) {
    std::string s(cycles_csv);
    std::size_t pos = 0;
    while (pos < s.size()) {
      std::size_t comma = s.find(',', pos);
      std::string tok = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      if (!tok.empty()) g_cycles.push_back(std::atoll(tok.c_str()));
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
  }
  if (out_path) {
    g_out.open(out_path, std::ios::out | std::ios::trunc);
    g_out << "# pyc_op_probe v1 cycles=" << g_cycles.size() << "\n";
  }
}
static bool is_selected(long long c) {
  for (long long x : g_cycles) if (x == c) return true;
  return false;
}
void set_cycle(long long cycle) {
  g_selected = is_selected(cycle);
  g_cycle_exec_ops = 0; g_cycle_exec_compute = 0; g_cycle_block_execs = 0; g_cycle_first_execs = 0;
  g_events.clear();
}
void cycle_end(long long cycle) {
  if (g_out.is_open() && g_selected) {
    g_out << "CYCLE " << cycle << ' ' << g_cycle_exec_ops << ' ' << g_cycle_exec_compute << ' '
          << g_cycle_block_execs << ' ' << g_cycle_first_execs << ' ' << g_events.size() << '\n';
    for (const auto &e : g_events) {
      g_out << "EV " << e.block << ' ' << e.first << ' ' << e.nwords;
      static const char hex[] = "0123456789abcdef";
      g_out << ' ';
      for (std::uint32_t w = 0; w < e.nwords; ++w) {
        for (int b = 60; b >= 0; b -= 4) g_out << hex[(e.mask[w] >> b) & 0xfu];
      }
      g_out << '\n';
    }
  }
  g_events.clear();
}
void finish() {
  if (g_out.is_open()) g_out.flush();
}
}  // namespace pyc_op_probe
