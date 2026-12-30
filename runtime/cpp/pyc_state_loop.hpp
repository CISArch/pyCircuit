#pragma once

#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <tuple>
#include <vector>

#include "pyc_bits.hpp"
#include "pyc_change_scheduler.hpp"

namespace pyc::cpp {

// State loops: all same-clock registers (RegLoop) or delay lines (DelayLoop)
// of one clock domain are updated by one generated loop instead of one call
// per object. Values are NOT merged in the IR: `q` stays the caller-owned
// Wire<W> (the model struct member), so comb reads, probe registry, trace and
// VCD paths need no adaptation.
//
// Semantics contract (matches the per-object pycReg / pycDelayLine):
//   compute(clkNow)   == tick_sample(clkNow) for every lane: one entry that
//     detects the edge from the level stored on the previous tick (rising
//     samples, falling drops the uncommitted sample, unchanged keeps the
//     no-sample path), so callers pass the level instead of picking a verb.
//   commit()          == tick_commit() for every lane; returns per-lane dirty
//     bitmaps (one bit per lane, 64 lanes per word) so the change-driven
//     fanout wake stays exactly as precise as the per-object path.

constexpr std::size_t loop_word_count(std::size_t lanes) {
  return (lanes + 63) / 64;
}

// Narrow lanes: a Wire<W> with W <= 8 stores its single word in one byte
// (Bits::storage_type == uint8_t). A lane keeps its q/d/init pointers in the
// uint64_t* slots of the lane tables, but when `narrow` is set they address one
// byte each and must only be accessed through lane_ld/lane_st (never as
// uint64_t). Narrow lanes are always one word wide; the staging arenas
// (qStore_, stages_, sampled_, qNext_) stay uint64_t, zero-extended.
namespace detail {
inline std::uint64_t lane_ld(const std::uint64_t *p, bool narrow) {
  return narrow ? std::uint64_t{*reinterpret_cast<const std::uint8_t *>(p)} : *p;
}
// Stores v into the lane unit at q; returns whether the stored value changed.
inline bool lane_st(std::uint64_t *q, std::uint64_t v, bool narrow) {
  if (narrow) {
    auto *b = reinterpret_cast<std::uint8_t *>(q);
    const auto nv = static_cast<std::uint8_t>(v);
    const bool changed = *b != nv;
    *b = nv;
    return changed;
  }
  const bool changed = *q != v;
  *q = v;
  return changed;
}
}  // namespace detail

inline unsigned signalIndex(std::vector<Wire<1> *> &sigs, Wire<1> *sig) {
  for (std::size_t i = 0; i < sigs.size(); ++i)
    if (sigs[i] == sig)
      return static_cast<unsigned>(i);
  sigs.push_back(sig);
  return static_cast<unsigned>(sigs.size() - 1);
}

// Root of the state-loop family (RegLoop / DelayLoop). The only state shared
// by every loop is the previous clock level: edge detection takes the clock
// level from the caller (group counterpart of ClockedElement::rise). Sampling
// and commit stay per-loop -- the two loops intentionally differ in pending
// bookkeeping and commit signatures, so this base is deliberately tiny.
class BaseLoop {
public:
  // The caller invokes the entries at a rising edge of the loop's clock.
  static bool rise(bool) { return true; }
};

// RegLoop: lanes of different widths share one loop, so the
// emitter groups by (loop id, fused) instead of (loop id, width, fused).
// Lane values are raw words (Wire<W>::data()). Phased lanes park their
// sampled next value in a packed arena (per-lane segment of kWords); fused
// lanes write q directly and never touch the arena. Write-intent probes
// read the lane storage itself (lane_write_data) after commit, so no second
// copy of the state is kept for observation. Semantics mirror the
// per-object pycReg exactly; the per-lane compare/copy loops are bounded
// by the runtime word count.
class RegLoop : public BaseLoop {
public:
  struct Lane {
    std::uint64_t *q;
    std::uint64_t *d;
    Wire<1> *rst;
    const std::uint64_t *init;
    unsigned words;  // ceil(width / 64), from the emitting reg
    bool narrow;     // one-byte storage (width <= 8): pointers address bytes
    Wire<1> *en;     // nullptr: the lane takes its next value on every edge
    bool enHooked;   // the emitter updates this lane's enable bit on publish

    Lane() : q(nullptr), d(nullptr), rst(nullptr), init(nullptr), words(0), narrow(false), en(nullptr), enHooked(false) {}
    Lane(std::uint64_t *q_, std::uint64_t *d_, Wire<1> *rst_,
         const std::uint64_t *init_, unsigned words_, Wire<1> *en_ = nullptr,
         bool enHooked_ = false)
        : q(q_), d(d_), rst(rst_), init(init_), words(words_),
          narrow(false), en(en_), enHooked(enHooked_) {}
    Lane(std::uint8_t *q_, std::uint8_t *d_, Wire<1> *rst_,
         const std::uint8_t *init_, unsigned words_, Wire<1> *en_ = nullptr,
         bool enHooked_ = false)
        : q(reinterpret_cast<std::uint64_t *>(q_)),
          d(reinterpret_cast<std::uint64_t *>(d_)), rst(rst_),
          init(reinterpret_cast<const std::uint64_t *>(init_)), words(words_),
          narrow(true), en(en_), enHooked(enHooked_) {
      assert(words_ == 1 && "narrow lanes are one word wide");
    }
  };

  // Lane data pointers are stored structure-of-arrays. Lanes of one loop share
  // the clock; reset and enable stay per lane: every distinct reset signal and
  // enable signal is read once per edge and folded into a lane bitmap, so the
  // update walks only visit the lanes the edge selects.
  void add_lanes(std::initializer_list<Lane> lanes) {
    for (const Lane &lane : lanes) {
      q_.push_back(lane.q);
      d_.push_back(lane.d);
      init_.push_back(lane.init);
      words_.push_back(lane.words);
      narrow_.push_back(lane.narrow);
      rstIdx_.push_back(signalIndex(rstSigs_, lane.rst));
      enIdx_.push_back(lane.en && !lane.enHooked
                           ? signalIndex(enSigs_, lane.en) + 1
                           : 0);
      enHooked_.push_back(lane.enHooked);
      laneOff_.push_back(qStore_.size());
      qStore_.resize(qStore_.size() + lane.words, 0);
      pending_.push_back(0);
    }
    n_ = q_.size();
    const std::size_t words = loop_word_count(n_);
    dirty_.assign(words, 0);
    pendingSeen_.assign(n_, 0);
    maskWords_ = words;
    rstLaneMask_.assign(rstSigs_.size() * words, 0);
    enLaneMask_.assign(enSigs_.size() * words, 0);
    alwaysMask_.assign(words, 0);
    for (std::size_t i = 0; i < n_; ++i) {
      const std::size_t word = i / 64;
      const std::uint64_t bit = std::uint64_t{1} << (i % 64);
      rstLaneMask_[rstIdx_[i] * words + word] |= bit;
      if (enIdx_[i] == 0)
        alwaysMask_[word] |= bit;
      else
        enLaneMask_[(enIdx_[i] - 1) * words + word] |= bit;
    }
    enCache_.assign(enSigs_.size(), 2);
    rstState_.assign(rstSigs_.size(), 0);
    rstProvided_.assign(rstSigs_.size(), 0);
    rstMask_.assign(words, 0);
    enMask_ = alwaysMask_;
    for (std::size_t i = 0; i < n_; ++i)
      if (enHooked_[i])
        enMask_[i / 64] &= ~(std::uint64_t{1} << (i % 64));
    selMask_.assign(words, 0);
    single_ = n_ == 1;
    pendingBase_ = pendingLanes_.data();
    pendingCount_ = pendingLanes_.size();
    oneWord_ = n_ >= 1 && n_ <= 64;
    for (std::size_t i = 0; oneWord_ && i < n_; ++i)
      oneWord_ = words_[i] == 1;
  }

  std::size_t size() const { return q_.size(); }

  // Enable bit of one lane, maintained by the producer's publish code: a
  // hooked lane costs nothing per edge until its enable changes. The
  // selection of the current edge stays frozen; the next refresh picks the
  // bit up.
  void set_lane_enable(std::size_t on_lane, bool on) {
    const std::uint64_t bit = std::uint64_t{1} << (on_lane % 64);
    const std::size_t w = on_lane / 64;
    if (on)
      enMask_[w] |= bit;
    else
      enMask_[w] &= ~bit;
  }

  // Lane dst_lane of dst takes its enable from the q of lane src_lane of
  // this loop: every commit that changed that q updates the dependent bit.
  // The list is short, so it is walked instead of the dirty bitmap.
  void add_enable_dep(std::size_t src_lane, RegLoop *dst, std::size_t dst_lane) {
    enableDeps_.push_back({src_lane, dst, dst_lane});
  }

  void push_enable_deps(const std::uint64_t *dirty) const {
    for (const auto &[src, dst, lane] : enableDeps_)
      if ((dirty[src / 64] >> (src % 64)) & 1)
        dst->set_lane_enable(lane, (q_[src][0] & 1) != 0);
  }

  std::size_t reset_count() const { return rstSigs_.size(); }
  // Reset state per signal for this edge, supplied by the emitter's
  // once-per-signal reads; a signal nobody reported is read from its wire.
  void set_reset(Wire<1> *rst, bool asserted) {
    const unsigned idx = signalIndex(rstSigs_, rst);
    if (idx >= rstState_.size()) {
      rstState_.resize(idx + 1, 0);
      rstProvided_.resize(idx + 1, 0);
    }
    rstState_[idx] = asserted;
    rstProvided_[idx] = 1;
  }

  // Fold the per-signal state into the lane bitmaps of this edge. Reset comes
  // from the emitter's once-per-signal reads; every enable signal is read here
  // and only a change touches the bitmap. The emitter refreshes every loop
  // before any of them commits an edge, so a lane never sees this edge's
  // new register values in its enable.
  void refresh_masks() {
    edgeOpen_ = true;
    const std::size_t words = selMask_.size();
    std::fill(rstMask_.begin(), rstMask_.end(), 0);
    bool anyReset = false;
    for (std::size_t s = 0; s < rstSigs_.size(); ++s) {
      const bool asserted = s < rstProvided_.size() && rstProvided_[s]
                                ? rstState_[s] != 0
                                : rstSigs_[s]->toBool();
      if (!asserted)
        continue;
      anyReset = true;
      const std::uint64_t *const lanes = &rstLaneMask_[s * words];
      for (std::size_t w = 0; w < words; ++w)
        rstMask_[w] |= lanes[w];
    }
    anyReset_ = anyReset;
    if (anyReset)
      for (std::size_t w = 0; w < words; ++w)
        selMask_[w] = rstMask_[w] | enMask_[w];
    else
      for (std::size_t w = 0; w < words; ++w)
        selMask_[w] = enMask_[w];
    for (std::size_t g = 0; g < enSigs_.size(); ++g) {
      const unsigned now = enSigs_[g]->toBool() ? 1 : 0;
      if (enCache_[g] == now)
        continue;
      enCache_[g] = now;
      const std::uint64_t *const lanes = &enLaneMask_[g * words];
      for (std::size_t w = 0; w < words; ++w) {
        if (now)
          enMask_[w] |= lanes[w];
        else
          enMask_[w] &= ~lanes[w];
        selMask_[w] = rstMask_[w] | enMask_[w];
      }
    }
  }

  // Called on every tick, so the stored level never goes stale even when a
  // falling tick has no uncommitted sample to drop.
  void compute(bool clkNow) {
    if (__builtin_expect(!rise(clkNow), 1)) {
      drop_pending();
      return;
    }
    if (!edgeOpen_)
      refresh_masks();
    compute_rise();
  }

  // Reset-hoisted entry points kept for the generated callers: the lane
  // bitmaps already carry the per-lane reset, so both verbs sample the same.
  void compute_fast(bool clkNow) { compute(clkNow); }
  void compute_reset(bool clkNow) { compute(clkNow); }

  void compute_rise() {
    pendingValid_ = true;
    mark_pending();
    const unsigned *const words = words_.data();
    const char *const narrow = narrow_.data();
    const std::size_t *const laneOff = laneOff_.data();
    std::uint64_t *const store = qStore_.data();
    const std::uint64_t *const *const inits = init_.data();
    const std::uint64_t *const *const ds = d_.data();
    if (!anyReset_) {
      for (std::size_t w = 0; w < maskWords_; ++w)
        walkWord(selMask_.data(), w, [&](unsigned bit) {
          const std::size_t i = w * 64 + bit;
          const std::uint64_t *src = ds[i];
          std::uint64_t *next = store + laneOff[i];
          if (words[i] == 1) {
            next[0] = detail::lane_ld(src, narrow[i] != 0);
          } else {
            for (unsigned k = 0; k < words[i]; ++k)
              next[k] = src[k];
          }
        });
      return;
    }
    const std::uint64_t *const rst = rstMask_.data();
    walk(selMask_.data(), [&](std::size_t i) {
      const std::uint64_t *src = test(rst, i) ? inits[i] : ds[i];
      std::uint64_t *next = store + laneOff[i];
      if (words[i] == 1) {
        next[0] = detail::lane_ld(src, narrow[i] != 0);
      } else {
        for (unsigned w = 0; w < words[i]; ++w)
          next[w] = src[w];
      }
    });
  }

  // Applies pending updates, writes back through the lane's q pointer, and
  // returns the per-lane dirty bitmap (bit i set == lane i's q changed).
  // The returned bitmap is consumed (and cleared) by the wake walk
  // (FusedLaneWake/FlatLaneWake::apply), so no upfront memset: the only
  // reader in generated code clears as it walks, and add_lanes
  // zero-initializes once.
  std::vector<std::uint64_t> &commit() {
    // One commit per edge: the runner calls commit() again on the falling
    // edge, where there is nothing left to apply. pending_ is deliberately
    // not cleared per lane: writes are observed after commit (see
    // lane_pending), so the flag has to outlive the apply.
    if (__builtin_expect(!pendingValid_, 0))
      return dirty_;
    pendingValid_ = false;
    const unsigned *const words = words_.data();
    const char *const narrow = narrow_.data();
    const std::size_t *const laneOff = laneOff_.data();
    const std::uint64_t *const store = qStore_.data();
    std::uint64_t *const *const qs = q_.data();
    std::uint64_t *const dirty = dirty_.data();
    for (std::size_t w = 0; w < maskWords_; ++w) {
      std::uint64_t mask = 0;
      walkWord(selMask_.data(), w, [&](unsigned bit) {
        const std::size_t i = w * 64 + bit;
        const std::uint64_t *next = store + laneOff[i];
        std::uint64_t *q = qs[i];
        bool changed;
        if (narrow[i]) {
          changed = detail::lane_st(q, next[0], true);
        } else {
          changed = false;
          for (unsigned k = 0; k < words[i]; ++k) {
            changed |= q[k] != next[k];
            q[k] = next[k];
          }
        }
        if (changed)
          mask |= std::uint64_t{1} << bit;
      });
      dirty[w] |= mask;
    }
    push_enable_deps(dirty);
    edgeOpen_ = false;
    return dirty_;
  }

  // Tick-fuse single-phase update: consumed (and cleared) by the wake walk
  // (FusedLaneWake/FlatLaneWake::apply) — see commit(). The reset-hoisted
  // spellings all resolve through the lane bitmaps.
  std::vector<std::uint64_t> &direct_commit() {
    if (!edgeOpen_)
      refresh_masks();
    return direct_commit_impl();
  }

  std::vector<std::uint64_t> &direct_commit_fast() { return direct_commit(); }
  std::vector<std::uint64_t> &direct_commit_reset() { return direct_commit(); }

  std::vector<std::uint64_t> &direct_commit_impl() {
    mark_pending();
    const unsigned *const words = words_.data();
    const char *const narrow = narrow_.data();
    const std::uint64_t *const *const inits = init_.data();
    const std::uint64_t *const *const ds = d_.data();
    std::uint64_t *const *const qs = q_.data();
    const std::uint64_t *const rst = rstMask_.data();
    std::uint64_t *const dirty = dirty_.data();
    for (std::size_t w = 0; w < maskWords_; ++w) {
      std::uint64_t mask = 0;
      walkWord(selMask_.data(), w, [&](unsigned bit) {
        const std::size_t i = w * 64 + bit;
        if (commit_src(qs[i], test(rst, i) ? inits[i] : ds[i], words[i],
                       narrow[i] != 0))
          mask |= std::uint64_t{1} << bit;
      });
      dirty[w] |= mask;
    }
    push_enable_deps(dirty);
    edgeOpen_ = false;
    return dirty_;
  }

  // Publish only the lanes whose bit is set in `marks` (word w carries lanes
  // 64w..64w+63) and that this edge selects. Item-for-item the same update as
  // direct_commit() — the same init/d selection and q write, the same dirty
  // bits, the same pending restart for the lanes a consumer bound via
  // lane_pending(). There is no shadow copy to refresh: write-intent probes
  // read the lane's own q (lane_write_data), which this walk writes directly.
  std::vector<std::uint64_t> &direct_commit_marked(const std::uint64_t *marks,
                                                   std::size_t words) {
    if (!edgeOpen_)
      refresh_masks();
    mark_pending();
    if (words == 0)
      return dirty_;
    const unsigned *const laneWords = words_.data();
    const char *const narrow = narrow_.data();
    const std::uint64_t *const *const inits = init_.data();
    const std::uint64_t *const *const ds = d_.data();
    std::uint64_t *const *const qs = q_.data();
    const std::uint64_t *const rst = rstMask_.data();
    const std::uint64_t *const sel = selMask_.data();
    std::uint64_t *const dirty = dirty_.data();
    for (std::size_t w = 0; w < words; ++w) {
      std::uint64_t bits = (marks[w] | rst[w]) & sel[w];
      std::uint64_t mask = 0;
      while (bits != 0) {
        const unsigned bit = static_cast<unsigned>(__builtin_ctzll(bits));
        bits &= bits - 1;
        const std::size_t i = w * 64 + bit;
        if (commit_src(qs[i], test(rst, i) ? inits[i] : ds[i], laneWords[i],
                       narrow[i] != 0))
          mask |= std::uint64_t{1} << bit;
      }
      dirty[w] |= mask;
    }
    push_enable_deps(dirty);
    edgeOpen_ = false;
    return dirty_;
  }

  // Fused single-phase commit driven from a generated table: tick_sample walks
  // one array of loops instead of emitting one gate/mark/commit block per loop.
  struct FusedWake {
    const unsigned *offsets = nullptr;  // lane prefix bounds, entries[lane] range
    const std::pair<unsigned, std::uint64_t> *entries = nullptr;
    unsigned words = 0;      // mark words
    std::uint64_t valid = 0; // lane bits in the last mark word

    // First fanout entry of one lane and the range of the entries behind
    // it, which few lanes have.
    struct Head {
      unsigned word;
      std::uint64_t mask;
      const std::pair<unsigned, std::uint64_t> *rest, *end;
    };

    // Marks the fanout words of one lane whose q changed.
    template <typename Comb>
    __attribute__((always_inline)) inline void wake(const Head &head,
                                                    Comb &comb) const {
      comb.markWordUnchecked(head.word, head.mask);
      for (const auto *k = head.rest, *e = head.end; k != e; ++k)
        comb.markWordUnchecked(k->first, k->second);
    }
  };

  // Marks and always-list are generated members; the wake tables are constexpr
  // rodata the generated registration points at once per loop. `pending` is
  // the walk word holding this loop's visit bit.
  void set_fused_commit(std::uint64_t *marks,
                        const std::pair<unsigned, std::uint64_t> *always,
                        unsigned alwaysCount, const unsigned *wakeOffsets,
                        const std::pair<unsigned, std::uint64_t> *wakeEntries,
                        unsigned words, std::uint64_t valid,
                        std::uint64_t *pending, std::uint64_t pendingMask) {
    fusedMarks_ = marks;
    fusedAlways_ = always;
    fusedAlwaysCount_ = alwaysCount;
    fusedWake_.offsets = wakeOffsets;
    fusedWake_.entries = wakeEntries;
    fusedWake_.words = words;
    fusedWake_.valid = valid;
    fusedPending_ = pending;
    fusedPendingMask_ = pendingMask;
    wakeHeads_.resize(q_.size());
    if (wakeEntries == nullptr)
      return;
    for (std::size_t i = 0; i < q_.size(); ++i) {
      FusedWake::Head head{0u, 0, nullptr, nullptr};
      const unsigned begin = wakeOffsets[i];
      if (begin != wakeOffsets[i + 1])
        head = {wakeEntries[begin].first, wakeEntries[begin].second,
                wakeEntries + begin + 1, wakeEntries + wakeOffsets[i + 1]};
      wakeHeads_[i] = head;
    }
  }

  // One body for every fused loop in the generated tick table. A loop without
  // comb fanout has no marks to honor and commits all selected lanes directly.
  template <typename Comb>
  __attribute__((always_inline)) inline void fused_commit(Comb &comb) {
    if (!edgeOpen_)
      refresh_masks();
    fused_commit_impl<false>(comb);
  }

  template <typename Comb>
  __attribute__((always_inline)) inline void fused_commit_fast(Comb &comb) {
    fused_commit(comb);
  }

  template <typename Comb>
  __attribute__((always_inline)) inline void fused_commit_reset(Comb &comb) {
    fused_commit(comb);
  }

  template <bool Reset, typename Comb>
  __attribute__((noinline)) void fused_commit_impl(Comb &comb) {
    constexpr bool r = Reset;
    (void)r;
    mark_pending();
    if (fusedWake_.entries == nullptr) {
      direct_commit_impl();
      return;
    }
    // A stale loop or a reset selects every lane; otherwise the
    // always-marked lanes join the marks set since the last visit.
    std::uint64_t anyReset = 0;
    if (fusedStale_) {
      for (unsigned w = 0; w + 1 < fusedWake_.words; ++w)
        fusedMarks_[w] = ~std::uint64_t{0};
      fusedMarks_[fusedWake_.words - 1] = fusedWake_.valid;
    } else {
      for (unsigned i = 0; i < fusedAlwaysCount_; ++i)
        fusedMarks_[fusedAlways_[i].first] |= fusedAlways_[i].second;
    }
    for (unsigned w = 0; w < fusedWake_.words; ++w)
      anyReset |= rstMask_[w];
    // One pass over the mark words: every marked lane is written back from
    // its next value and wakes its fanout at once, in place of the dirty
    // bitmap round trip. The marks carry real lane bits only (the emitter
    // fills the last mark word with the lane tail mask), so no set bit can
    // index past q_.size().
    const unsigned *const laneWords = words_.data();
    const char *const laneNarrow = narrow_.data();
    const std::uint64_t *const *const inits = init_.data();
    const std::uint64_t *const *const ds = d_.data();
    std::uint64_t *const *const qp = q_.data();
    const std::uint64_t *const rst = rstMask_.data();
    const std::uint64_t *const sel = selMask_.data();
    const std::uint64_t *const *const tables[2] = {ds, inits};
    const bool hasDeps = !enableDeps_.empty();
    for (unsigned w = 0; w < fusedWake_.words; ++w) {
      const std::uint64_t rstw = rst[w];
      std::uint64_t bits = (fusedMarks_[w] | rstw) & sel[w];
      std::uint64_t mask = 0;
      fusedMarks_[w] = 0;
      if (rstw == 0) {
        while (bits != 0) {
          const unsigned bit = static_cast<unsigned>(__builtin_ctzll(bits));
          bits &= bits - 1;
          const std::size_t i = w * 64 + bit;
          if (commit_src(qp[i], ds[i], laneWords[i], laneNarrow[i] != 0)) {
            if (hasDeps)
              mask |= std::uint64_t{1} << bit;
            fusedWake_.wake(wakeHeads_[i], comb);
          }
        }
      } else {
        while (bits != 0) {
          const unsigned bit = static_cast<unsigned>(__builtin_ctzll(bits));
          bits &= bits - 1;
          const std::size_t i = w * 64 + bit;
          const std::uint64_t *const *srcs = tables[(rstw >> bit) & 1];
          if (commit_src(qp[i], srcs[i], laneWords[i], laneNarrow[i] != 0)) {
            if (hasDeps)
              mask |= std::uint64_t{1} << bit;
            fusedWake_.wake(wakeHeads_[i], comb);
          }
        }
      }
      if (hasDeps)
        dirty_[w] |= mask;
    }
    fusedStale_ = anyReset != 0;
    if (hasDeps)
      push_enable_deps(dirty_.data());
    edgeOpen_ = false;
    // Lanes a consumer bound via lane_pending() need the write-intent flags
    // at every edge: re-arm the visit bit so the next edge visits again.
    if (!pendingLanes_.empty())
      *fusedPending_ |= fusedPendingMask_;
  }

  // Diagnostic/helper reset of the consumed-in-place dirty bitmap; generated
  // code never calls this (the wake walks clear as they consume).
  void clearDirty() { dirty_.assign(loop_word_count(q_.size()), 0); }

  // Probe/trace write-intent bindings: stable addresses for lane i's pending
  // flag and sampled next value (mirror pycReg::pending/qNext). pending_
  // stores char with values exactly 0/1; bool has the same object
  // representation on the Itanium ABI and consumers only test truthiness.
  bool *lane_pending(std::size_t i) {
    if (!pendingSeen_[i]) {
      pendingSeen_[i] = 1;
      pendingLanes_.push_back(i);
      probeBound_ = true;
      pendingBase_ = pendingLanes_.data();
      pendingCount_ = pendingLanes_.size();
      if (fusedPending_ != nullptr)
        *fusedPending_ |= fusedPendingMask_;
    }
    return reinterpret_cast<bool *>(&pending_[i]);
  }
  // Write-intent data for lane i: the lane's own q storage. Callers
  // reinterpret it as Wire<W> (Bits is standard-layout with words_ as its
  // only member); it is read after commit, when q holds the written value.
  void *lane_write_data(std::size_t i) { return q_[i]; }

private:
  // Visits the lanes selected in word w: straight through when every lane of
  // the word is selected, otherwise bit by bit.
  template <typename Fn>
  static void walkWord(const std::uint64_t *bits, std::size_t w, Fn &&fn) {
    std::uint64_t rest = bits[w];
    if (rest == ~std::uint64_t{0}) {
      for (unsigned bit = 0; bit < 64; ++bit)
        fn(bit);
      return;
    }
    while (rest != 0) {
      const unsigned bit = static_cast<unsigned>(__builtin_ctzll(rest));
      rest &= rest - 1;
      fn(bit);
    }
  }

  template <typename Fn>
  void walk(const std::uint64_t *bits, Fn &&fn) const {
    for (std::size_t w = 0; w < maskWords_; ++w)
      walkWord(bits, w, [&](unsigned bit) { fn(w * 64 + bit); });
  }

  static bool test(const std::uint64_t *bits, std::size_t i) {
    return (bits[i / 64] >> (i % 64)) & 1;
  }

  static void mark_bit(std::uint64_t *bits, std::size_t i) {
    bits[i / 64] |= std::uint64_t{1} << (i % 64);
  }

  // Writes one lane back from src; returns whether q changed.
  __attribute__((always_inline)) inline static bool commit_src(
      std::uint64_t *q, const std::uint64_t *src, unsigned words, bool narrow) {
    if (words == 1)
      return detail::lane_st(q, detail::lane_ld(src, narrow), narrow);
    bool changed = false;
    for (unsigned w = 0; w < words; ++w) {
      changed |= q[w] != src[w];
      q[w] = src[w];
    }
    return changed;
  }

  void mark_pending() {
    const std::size_t *const lanes = pendingBase_;
    for (std::size_t k = 0; k < pendingCount_; ++k)
      pending_[lanes[k]] = test(selMask_.data(), lanes[k]);
  }

  void clear_pending() {
    char *const p = pending_.data();
    for (std::size_t i = 0; i < pending_.size(); ++i)
      p[i] = 0;
  }

  void drop_pending() {
    pendingValid_ = false;
    // commit() is gated by pendingValid_ alone: only a probe bound to a lane
    // reads the dropped flags, so an unbound loop skips the clear.
    if (!pendingLanes_.empty())
      clear_pending();
  }

  std::vector<std::uint64_t *> q_;
  std::vector<std::uint64_t *> d_;
  std::vector<const std::uint64_t *> init_;
  std::vector<unsigned> words_;
  std::vector<char> narrow_;  // lane storage is one byte (width <= 8)
  std::vector<unsigned> rstIdx_;  // per lane reset signal
  std::vector<unsigned> enIdx_;   // per lane enable signal + 1; 0: always
  std::vector<char> enHooked_;    // per lane: enable bit updated on publish
  std::vector<std::tuple<std::size_t, RegLoop *, std::size_t>>
      enableDeps_;                // (source lane, dependent loop, dependent lane)
  std::vector<Wire<1> *> rstSigs_;
  std::vector<Wire<1> *> enSigs_;
  std::vector<std::uint64_t> rstLaneMask_;
  std::vector<std::uint64_t> enLaneMask_;
  std::vector<std::uint64_t> alwaysMask_;
  std::vector<unsigned> enCache_;  // 0/1 last read; 2: never read
  std::vector<char> rstState_;
  std::vector<char> rstProvided_;
  std::vector<std::uint64_t> rstMask_;
  std::vector<std::uint64_t> enMask_;
  std::vector<std::uint64_t> selMask_;
  std::vector<std::uint64_t> qStore_;
  std::vector<std::size_t> laneOff_;
  std::vector<char> pending_;
  std::vector<std::size_t> pendingLanes_;  // lanes bound via lane_pending()
  std::vector<char> pendingSeen_;
  std::vector<std::uint64_t> dirty_;
  bool pendingValid_ = false;  // compute ran, commit still owes this edge
  bool edgeOpen_ = false;      // masks of this edge were read, no commit yet
  bool anyReset_ = false;      // a reset signal of this loop is asserted now
  std::size_t n_ = 0;
  std::size_t maskWords_ = 0;
  std::size_t pendingCount_ = 0;
  const std::size_t *pendingBase_ = nullptr;
  bool single_ = false;      // exactly one lane
  bool oneWord_ = false;     // one dirty word, every lane one word wide
  bool probeBound_ = false;  // a consumer bound a lane via lane_pending()
  bool fusedStale_ = true;
  std::uint64_t *fusedMarks_ = nullptr;
  const std::pair<unsigned, std::uint64_t> *fusedAlways_ = nullptr;
  unsigned fusedAlwaysCount_ = 0;
  std::uint64_t *fusedPending_ = nullptr;
  std::uint64_t fusedPendingMask_ = 0;
  FusedWake fusedWake_{};
  std::vector<FusedWake::Head> wakeHeads_;  // per lane, set by set_fused_commit
};

// Width-erased DelayLoop: lanes of different widths share one loop (the
// emitter groups by clock and depth only). Per-lane depth and width vary,
// so stage rings, sampled and qNext are per-lane word vectors of
// lane.words entries; tap reads build a Wire<W> on the fly via the
// explicit template argument the emitter knows.
class DelayLoop : public BaseLoop {
public:
  struct Lane {
    std::uint64_t *q;
    std::uint64_t *d;
    Wire<1> *rst;
    const std::uint64_t *init;
    unsigned depth;  // verifier-guaranteed > 1
    unsigned words;  // ceil(width / 64)
    bool narrow;     // one-byte storage (width <= 8): pointers address bytes

    Lane() : q(nullptr), d(nullptr), rst(nullptr), init(nullptr), depth(0), words(0), narrow(false) {}
    Lane(std::uint64_t *q_, std::uint64_t *d_, Wire<1> *rst_,
         const std::uint64_t *init_, unsigned depth_, unsigned words_)
        : q(q_), d(d_), rst(rst_), init(init_), depth(depth_),
          words(words_), narrow(false) {}
    Lane(std::uint8_t *q_, std::uint8_t *d_, Wire<1> *rst_,
         const std::uint8_t *init_, unsigned depth_, unsigned words_)
        : q(reinterpret_cast<std::uint64_t *>(q_)),
          d(reinterpret_cast<std::uint64_t *>(d_)), rst(rst_),
          init(reinterpret_cast<const std::uint64_t *>(init_)), depth(depth_),
          words(words_), narrow(true) {
      assert(words_ == 1 && "narrow lanes are one word wide");
    }

    // Word w of d / init as a plain value (narrow lanes read their byte).
    std::uint64_t d_word(unsigned w) const {
      return narrow ? std::uint64_t{reinterpret_cast<const std::uint8_t *>(d)[w]} : d[w];
    }
    std::uint64_t init_word(unsigned w) const {
      return narrow ? std::uint64_t{reinterpret_cast<const std::uint8_t *>(init)[w]}
                    : init[w];
    }
  };

  void add_lanes(std::initializer_list<Lane> lanes) {
    for (const Lane &lane : lanes) {
      if (!lanes_.empty() && lane.rst != lanes_.front().rst)
        sharedCtrl_ = false;
      lanes_.push_back(lane);
      stages_.emplace_back(std::size_t(lane.depth) * lane.words, 0);
      head_.push_back(0);
      sampled_.emplace_back(lane.words, 0);
      qNext_.emplace_back(lane.words, 0);
      pendingReset_.push_back(0);
      pending_.push_back(0);
      rstIdx_.push_back(signalIndex(rstSigs_, lane.rst));
    }
    dirty_.assign(loop_word_count(lanes_.size()), 0);
    advanced_.assign(loop_word_count(lanes_.size()), 0);
    rstState_.assign(rstSigs_.size(), 0);
  }

  std::size_t size() const { return lanes_.size(); }

  // Reset state per signal for this edge, supplied by the emitter's
  // once-per-signal reads; a lane falls back to its own wire when no state
  // was supplied.
  void set_reset(Wire<1> *rst, bool asserted) {
    const unsigned idx = signalIndex(rstSigs_, rst);
    if (idx >= rstState_.size())
      rstState_.resize(idx + 1, 0);
    rstState_[idx] = asserted;
    rstProvided_ = true;
  }

  // Same single verb as RegLoop: the level decides the edge, so a tick that
  // reports the falling level keeps the stored level honest for the next one.
  void compute(bool clkNow) {
    if (__builtin_expect(!rise(clkNow), 1)) {
      clear_pending();
      return;
    }
    compute_rise();
  }

  // Reset-hoisted entry points shared with the RegLoop dispatch.
  void compute_fast(bool clkNow) {
    if (__builtin_expect(!rise(clkNow), 1)) {
      clear_pending();
      return;
    }
    compute_rise();
  }

  void compute_reset(bool clkNow) {
    if (__builtin_expect(!rise(clkNow), 1)) {
      clear_pending();
      return;
    }
    compute_rise();
  }

  void compute_rise() {
    const std::size_t n = lanes_.size();
    for (std::size_t i = 0; i < n; ++i) {
      const Lane &lane = lanes_[i];
      const bool r = rstProvided_ ? rstState_[rstIdx_[i]] != 0
                                  : lane.rst->toBool();
      pendingReset_[i] = r;
      pending_[i] = 1;
      if (r) {
        for (unsigned w = 0; w < lane.words; ++w)
          qNext_[i][w] = lane.init_word(w);
        continue;
      }
      for (unsigned w = 0; w < lane.words; ++w)
        sampled_[i][w] = lane.d_word(w);
      const std::uint64_t *stage =
          stages_[i].data() +
          std::size_t(next_head(i, lane.depth)) * lane.words;
      for (unsigned w = 0; w < lane.words; ++w)
        qNext_[i][w] = stage[w];
    }
  }

  struct CommitResult {
    const std::vector<std::uint64_t> &tailDirty;
    const std::vector<std::uint64_t> &advanced;
  };

  CommitResult commit() {
    const std::size_t n = lanes_.size();
    zero_words(dirty_);
    zero_words(advanced_);
    for (std::size_t i = 0; i < n; ++i) {
      if (__builtin_expect(pending_[i] != 0, 0)) {
        const Lane &lane = lanes_[i];
        std::uint64_t *q = lane.q;
        const std::uint64_t *next = qNext_[i].data();
        bool changed = false;
        if (lane.narrow) {
          changed = detail::lane_st(q, next[0], true);
        } else {
          for (unsigned w = 0; w < lane.words; ++w) {
            changed |= q[w] != next[w];
            q[w] = next[w];
          }
        }
        if (pendingReset_[i]) {
          for (unsigned s = 0; s < lane.depth; ++s)
            for (unsigned w = 0; w < lane.words; ++w)
              stages_[i][std::size_t(s) * lane.words + w] = lane.init_word(w);
          head_[i] = 0;
        } else {
          std::uint64_t *stage =
              stages_[i].data() + std::size_t(head_[i]) * lane.words;
          for (unsigned w = 0; w < lane.words; ++w)
            stage[w] = sampled_[i][w];
          head_[i] = next_head(i, lane.depth);
        }
        pending_[i] = 0;
        mark_bit(advanced_.data(), i);
        if (changed)
          mark_bit(dirty_.data(), i);
      }
    }
    return CommitResult{dirty_, advanced_};
  }

  bool *lane_pending(std::size_t i) {
    return reinterpret_cast<bool *>(&pending_[i]);
  }
  // Per-lane segment of lane.words uint64_t entries; callers reinterpret it as
  // Wire<W> (Bits is standard-layout with words_ as its only member). A
  // narrow Wire<W> reads the low byte of entry 0 (little-endian host, enforced
  // in pyc_bits.hpp), which holds the zero-extended value.
  void *lane_qnext_raw(std::size_t i) { return qNext_[i].data(); }

  // Committed tap read for lane i (mirror pycDelayLine::tap); the
  // emitter passes the width it knows as an explicit template argument.
  template <unsigned Width>
  Wire<Width> lane_tap(std::size_t i, unsigned depth) const {
    Wire<Width> out;
    tapWords(i, depth, out);
    return out;
  }

  // tap_next for per-tap _qNext wires: recompute exactly like
  // pycDelayLine::tap_next for lane i.
  template <unsigned Width>
  Wire<Width> lane_tap_next(std::size_t i, unsigned depth) const {
    const Lane &lane = lanes_[i];
    if (pendingReset_[i]) {
      Wire<Width> out;
      for (unsigned w = 0; w < lane.words; ++w)
        out.setWord(w, lane.init_word(w));
      return out;
    }
    if (!pending_[i])
      return lane_tap<Width>(i, depth);
    if (depth == 1) {
      Wire<Width> out;
      for (unsigned w = 0; w < lane.words; ++w)
        out.setWord(w, sampled_[i][w]);
      return out;
    }
    return lane_tap<Width>(i, depth - 1);
  }

private:
  template <unsigned Width>
  void tapWords(std::size_t i, unsigned depth, Wire<Width> &out) const {
    const Lane &lane = lanes_[i];
    // Caller passes 1..Depth (verifier-guaranteed); ring layout matches
    // pycDelayLine::stages/head.
    unsigned idx = head_[i] + lane.depth - depth;
    if (idx >= lane.depth)
      idx -= lane.depth;
    const std::uint64_t *stage =
        stages_[i].data() + std::size_t(idx) * lane.words;
    for (unsigned w = 0; w < lane.words; ++w)
      out.setWord(w, stage[w]);
  }
  unsigned next_head(std::size_t i, unsigned depth) const {
    unsigned h = head_[i] + 1u;
    return h == depth ? 0u : h;
  }
  static void zero_words(std::vector<std::uint64_t> &v) {
    for (std::size_t i = 0; i < v.size(); ++i)
      v[i] = 0;
  }
  void clear_pending() {
    char *const p = pending_.data();
    for (std::size_t i = 0; i < pending_.size(); ++i)
      p[i] = 0;
  }

  std::vector<Lane> lanes_;
  std::vector<std::vector<std::uint64_t>> stages_;
  std::vector<unsigned> head_;
  std::vector<std::vector<std::uint64_t>> sampled_;
  std::vector<std::vector<std::uint64_t>> qNext_;
  std::vector<char> pending_;       // 0/1, stable address via lane_pending
  std::vector<unsigned> rstIdx_;
  std::vector<Wire<1> *> rstSigs_;
  std::vector<char> rstState_;
  bool rstProvided_ = false;
  std::vector<char> pendingReset_;  // 0/1
  std::vector<std::uint64_t> dirty_;
  std::vector<std::uint64_t> advanced_;
  bool sharedCtrl_ = true;  // all lanes share one rst pointer
};

}  // namespace pyc::cpp
