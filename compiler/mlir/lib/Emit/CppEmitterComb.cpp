#include "CppEmitterImpl.h"

using namespace mlir;

namespace pyc {
namespace cpp_emit {

struct PartialWakeMark {
  unsigned word = 0;
  uint64_t bit = 0;
  uint64_t used = 0;
};

static llvm::APInt lowBitsMask(unsigned width, unsigned bits) {
  if (bits == 0 || width == 0)
    return llvm::APInt::getZero(width);
  if (bits >= width)
    return llvm::APInt::getAllOnes(width);
  return llvm::APInt::getLowBitsSet(width, bits);
}

static bool addBitRequirement(llvm::DenseMap<Value, llvm::APInt> &req,
                              Value value, const llvm::APInt &mask) {
  unsigned width = bitWidth(value.getType());
  if (width == 0)
    return false;
  llvm::APInt clipped = mask.zextOrTrunc(width);
  auto it = req.find(value);
  if (it == req.end())
    req.try_emplace(value, std::move(clipped));
  else
    it->second |= clipped;
  return true;
}

CombInputBitUse computeCombInputBitUse(pyc::CombOp comb) {
  CombInputBitUse out;
  if (comb.getBody().empty())
    return out;
  Block &block = comb.getBody().front();
  if (block.getNumArguments() != comb.getNumOperands())
    return out;
  auto yield = dyn_cast<pyc::YieldOp>(block.getTerminator());
  if (!yield)
    return out;

  llvm::DenseMap<Value, llvm::APInt> req;
  for (Value operand : yield.getOperands()) {
    unsigned width = bitWidth(operand.getType());
    if (width == 0 ||
        !addBitRequirement(req, operand, llvm::APInt::getAllOnes(width)))
      return out;
  }

  llvm::SmallVector<Operation *> ops;
  for (Operation &op : block.without_terminator())
    ops.push_back(&op);
  auto add = [&](Value value, const llvm::APInt &mask) {
    return addBitRequirement(req, value, mask);
  };
  auto full = [](Value value) {
    return llvm::APInt::getAllOnes(bitWidth(value.getType()));
  };
  for (Operation *op : llvm::reverse(ops)) {
    if (op->getNumResults() != 1)
      return out;
    Value result = op->getResult(0);
    unsigned resultWidth = bitWidth(result.getType());
    if (resultWidth == 0)
      return out;
    auto it = req.find(result);
    if (it == req.end() || it->second.isZero())
      continue;
    const llvm::APInt m = it->second;
    bool ok = true;
    if (isa<pyc::ConstantOp, arith::ConstantOp>(op)) {
    } else if (auto a = dyn_cast<pyc::AliasOp>(op)) {
      ok = add(a.getIn(), m);
    } else if (auto ex = dyn_cast<pyc::ExtractOp>(op)) {
      unsigned inputWidth = bitWidth(ex.getIn().getType());
      unsigned lsb = static_cast<unsigned>(ex.getLsbAttr().getInt());
      llvm::APInt mm = llvm::APInt::getZero(inputWidth);
      if (inputWidth != 0 && lsb < inputWidth) {
        unsigned room = inputWidth - lsb;
        llvm::APInt low = m;
        if (low.getBitWidth() > room)
          low = low.trunc(room);
        low = low.zext(inputWidth);
        mm = lsb ? low.shl(lsb) : low;
      }
      ok = add(ex.getIn(), mm);
    } else if (auto t = dyn_cast<pyc::TruncOp>(op)) {
      ok = add(t.getIn(), m);
    } else if (auto z = dyn_cast<pyc::ZextOp>(op)) {
      ok = add(z.getIn(), m);
    } else if (auto s = dyn_cast<pyc::SextOp>(op)) {
      unsigned inputWidth = bitWidth(s.getIn().getType());
      llvm::APInt mm = m.zextOrTrunc(inputWidth);
      if (inputWidth != 0 && m.getBitWidth() > inputWidth &&
          !m.lshr(inputWidth).isZero())
        mm.setBit(inputWidth - 1);
      ok = add(s.getIn(), mm);
    } else if (auto s = dyn_cast<pyc::ShliOp>(op)) {
      unsigned amount = static_cast<unsigned>(s.getAmountAttr().getInt());
      ok = add(s.getIn(), amount >= resultWidth
                             ? llvm::APInt::getZero(resultWidth)
                             : m.lshr(amount));
    } else if (auto s = dyn_cast<pyc::LshriOp>(op)) {
      unsigned amount = static_cast<unsigned>(s.getAmountAttr().getInt());
      ok = add(s.getIn(), amount >= resultWidth
                             ? llvm::APInt::getZero(resultWidth)
                             : m.shl(amount));
    } else if (auto s = dyn_cast<pyc::AshriOp>(op)) {
      unsigned inputWidth = bitWidth(s.getIn().getType());
      unsigned amount = static_cast<unsigned>(s.getAmountAttr().getInt());
      llvm::APInt mm = llvm::APInt::getZero(inputWidth);
      if (amount == 0) {
        mm = m.zextOrTrunc(inputWidth);
      } else if (amount < inputWidth) {
        mm = m.zextOrTrunc(inputWidth).shl(amount);
        if (!m.lshr(inputWidth - amount).isZero())
          mm.setBit(inputWidth - 1);
      } else if (!m.isZero() && inputWidth != 0) {
        mm.setBit(inputWidth - 1);
      }
      ok = add(s.getIn(), mm);
    } else if (auto s = dyn_cast<pyc::ShlOp>(op)) {
      ok = add(s.getIn(), full(s.getIn())) &&
           add(s.getAmount(), full(s.getAmount()));
    } else if (auto s = dyn_cast<pyc::LshrOp>(op)) {
      ok = add(s.getIn(), full(s.getIn())) &&
           add(s.getAmount(), full(s.getAmount()));
    } else if (auto s = dyn_cast<pyc::AshrOp>(op)) {
      ok = add(s.getIn(), full(s.getIn())) &&
           add(s.getAmount(), full(s.getAmount()));
    } else if (auto b = dyn_cast<pyc::AndOp>(op)) {
      ok = add(b.getLhs(), m) && add(b.getRhs(), m);
    } else if (auto b = dyn_cast<pyc::OrOp>(op)) {
      ok = add(b.getLhs(), m) && add(b.getRhs(), m);
    } else if (auto b = dyn_cast<pyc::XorOp>(op)) {
      ok = add(b.getLhs(), m) && add(b.getRhs(), m);
    } else if (auto n = dyn_cast<pyc::NotOp>(op)) {
      ok = add(n.getIn(), m);
    } else if (auto c = dyn_cast<pyc::EqOp>(op)) {
      ok = add(c.getLhs(), full(c.getLhs())) &&
           add(c.getRhs(), full(c.getRhs()));
    } else if (auto c = dyn_cast<pyc::UltOp>(op)) {
      ok = add(c.getLhs(), full(c.getLhs())) &&
           add(c.getRhs(), full(c.getRhs()));
    } else if (auto c = dyn_cast<pyc::SltOp>(op)) {
      ok = add(c.getLhs(), full(c.getLhs())) &&
           add(c.getRhs(), full(c.getRhs()));
    } else if (auto mux = dyn_cast<pyc::MuxOp>(op)) {
      ok = add(mux.getSel(), full(mux.getSel())) && add(mux.getA(), m) &&
           add(mux.getB(), m);
    } else if (auto a = dyn_cast<pyc::AddOp>(op)) {
      unsigned carryBits = m.getActiveBits();
      ok = add(a.getLhs(),
               lowBitsMask(bitWidth(a.getLhs().getType()), carryBits)) &&
           add(a.getRhs(),
               lowBitsMask(bitWidth(a.getRhs().getType()), carryBits));
    } else if (auto a = dyn_cast<pyc::SubOp>(op)) {
      unsigned carryBits = m.getActiveBits();
      ok = add(a.getLhs(),
               lowBitsMask(bitWidth(a.getLhs().getType()), carryBits)) &&
           add(a.getRhs(),
               lowBitsMask(bitWidth(a.getRhs().getType()), carryBits));
    } else if (auto a = dyn_cast<pyc::MulOp>(op)) {
      ok = add(a.getLhs(), full(a.getLhs())) &&
           add(a.getRhs(), full(a.getRhs()));
    } else if (auto d = dyn_cast<pyc::UdivOp>(op)) {
      ok = add(d.getLhs(), full(d.getLhs())) &&
           add(d.getRhs(), full(d.getRhs()));
    } else if (auto d = dyn_cast<pyc::UremOp>(op)) {
      ok = add(d.getLhs(), full(d.getLhs())) &&
           add(d.getRhs(), full(d.getRhs()));
    } else if (auto d = dyn_cast<pyc::SdivOp>(op)) {
      ok = add(d.getLhs(), full(d.getLhs())) &&
           add(d.getRhs(), full(d.getRhs()));
    } else if (auto d = dyn_cast<pyc::SremOp>(op)) {
      ok = add(d.getLhs(), full(d.getLhs())) &&
           add(d.getRhs(), full(d.getRhs()));
    } else if (auto c = dyn_cast<pyc::ConcatOp>(op)) {
      unsigned pos = 0;
      for (Value in : llvm::reverse(c.getInputs())) {
        unsigned iw = bitWidth(in.getType());
        if (iw == 0) {
          ok = false;
          break;
        }
        if (pos >= resultWidth)
          break;
        llvm::APInt slice = m.lshr(pos);
        if (slice.getBitWidth() > iw)
          slice = slice.trunc(iw);
        else if (slice.getBitWidth() < iw)
          slice = slice.zext(iw);
        if (!add(in, slice)) {
          ok = false;
          break;
        }
        pos += iw;
      }
    } else if (auto p = dyn_cast<pyc::PrioSelectOp>(op)) {
      ok = add(p.getDefaultValue(), m);
      for (Value v : p.getVals())
        ok = ok && add(v, m);
      for (Value c : p.getConds())
        ok = ok && add(c, full(c));
    } else if (auto s = dyn_cast<pyc::IndexedSelectOp>(op)) {
      ok = add(s.getIndex(), full(s.getIndex())) &&
           add(s.getDefaultValue(), m);
      for (Value arm : s.getArms())
        ok = ok && add(arm, m);
    } else if (auto s = dyn_cast<arith::SelectOp>(op)) {
      ok = add(s.getCondition(), full(s.getCondition())) &&
           add(s.getTrueValue(), m) && add(s.getFalseValue(), m);
    } else {
      return out;
    }
    if (!ok)
      return out;
  }

  for (Value arg : block.getArguments()) {
    unsigned width = bitWidth(arg.getType());
    if (width == 0)
      return out;
    auto it = req.find(arg);
    out.masks.push_back(it == req.end() ? llvm::APInt::getZero(width)
                                        : it->second);
  }
  out.valid = true;
  return out;
}

// Fanout wake of `value` as sorted (comb dirty word, OR mask) pairs, merged
// per word: up to 64 combs sharing a dirty word collapse to one store.
// Appends to `out` without merging across prior entries.
void collectFanoutWordMasks(
    Value value, const EmissionSchedule &schedule,
    const llvm::DenseMap<Operation *, unsigned> &combIndices,
    llvm::SmallVectorImpl<std::pair<unsigned, uint64_t>> &out) {
  auto sourceIt = schedule.valueToNode.find(value);
  if (sourceIt == schedule.valueToNode.end())
    return;

  llvm::SmallSet<unsigned, 8> uniqueFanouts;
  for (uint64_t targetId : schedule.nodes[sourceIt->second].fanout) {
    const EmissionScheduleNode &target = schedule.nodes[targetId];
    if (!isa<pyc::CombOp>(target.operation))
      continue;
    auto it = combIndices.find(target.operation);
    if (it != combIndices.end())
      uniqueFanouts.insert(it->second);
  }
  llvm::SmallVector<unsigned> fanouts(uniqueFanouts.begin(),
                                      uniqueFanouts.end());
  llvm::sort(fanouts);
  const std::size_t start = out.size();
  for (unsigned fanout : fanouts) {
    unsigned word = fanout / 64;
    uint64_t mask = uint64_t{1} << (fanout % 64);
    if (out.size() > start && out.back().first == word)
      out.back().second |= mask;
    else
      out.emplace_back(word, mask);
  }
}

static void emitFanoutWordMasks(
    llvm::ArrayRef<std::pair<unsigned, uint64_t>> wordMasks, Value value,
    llvm::raw_ostream &os, NameTable &nt, llvm::StringRef indent = "      ",
    bool deferredWake = false, llvm::StringRef guard = {}) {
  if (wordMasks.empty())
    return;
  const std::string guarded = guard.empty() ? "" : " & " + guard.str();
  if (wordMasks.size() == 1) {
    // Single fanout word: mark it directly instead of a loop over a table.
    const auto &wm = wordMasks.front();
    if (deferredWake)
      os << indent << "_pyc_wake[" << wm.first << "u] |= 0x"
         << llvm::utohexstr(wm.second) << "ull" << guarded << ";\n";
    else
      os << indent << "_pyc_comb_dirty.markWordUnchecked(" << wm.first
         << "u, 0x" << llvm::utohexstr(wm.second) << "ull" << guarded << ");\n";
    return;
  }
  std::string fanoutName = "_pyc_direct_fanout_" + sanitizeId(nt.get(value));
  os << indent << "static constexpr std::array<std::pair<unsigned, std::uint64_t>, "
     << wordMasks.size() << "> " << fanoutName << "{{";
  llvm::interleaveComma(wordMasks, os, [&](const auto &wm) {
    os << "{" << wm.first << "u, 0x" << llvm::utohexstr(wm.second) << "ull}";
  });
  os << "}};\n";
  os << indent << "for (const auto &[_pyc_w, _pyc_m] : " << fanoutName << ")\n";
  if (deferredWake)
    os << indent << "  _pyc_wake[_pyc_w] |= _pyc_m" << guarded << ";\n";
  else
    os << indent << "  _pyc_comb_dirty.markWordUnchecked(_pyc_w, _pyc_m" << guarded
       << ");\n";
}

void emitMetadataCombFanout(Value value, llvm::raw_ostream &os,
                            const EmissionSchedule &schedule,
                            const llvm::DenseMap<Operation *, unsigned> &combIndices,
                            NameTable &nt, llvm::StringRef indent,
                            bool deferredWake, llvm::StringRef guard) {
  llvm::SmallVector<std::pair<unsigned, uint64_t>> wordMasks;
  collectFanoutWordMasks(value, schedule, combIndices, wordMasks);
  emitFanoutWordMasks(wordMasks, value, os, nt, indent, deferredWake, guard);
}

// Splits a comb result's comb fanout into whole-value marks and per-consumer
// gated marks whose used-bit mask is a proper subset of a single-word result.
static void collectWakeFanoutMarks(
    Value value, const EmissionSchedule &schedule,
    const llvm::DenseMap<Operation *, unsigned> &combIndices,
    const CombBitUseInfo &bitUse,
    llvm::SmallVectorImpl<std::pair<unsigned, uint64_t>> &fullOut,
    llvm::SmallVectorImpl<PartialWakeMark> &partialOut) {
  auto sourceIt = schedule.valueToNode.find(value);
  if (sourceIt == schedule.valueToNode.end())
    return;
  const unsigned width = bitWidth(value.getType());
  llvm::SmallSet<unsigned, 8> seen;
  for (uint64_t targetId : schedule.nodes[sourceIt->second].fanout) {
    const EmissionScheduleNode &target = schedule.nodes[targetId];
    if (!isa<pyc::CombOp>(target.operation))
      continue;
    auto it = combIndices.find(target.operation);
    if (it == combIndices.end() || !seen.insert(it->second).second)
      continue;
    const unsigned consumer = it->second;
    bool gated = false;
    uint64_t used = 0;
    if (width > 0 && width <= 64) {
      auto combIt = bitUse.usedByConsumer.find(target.operation);
      if (combIt != bitUse.usedByConsumer.end()) {
        auto maskIt = combIt->second.find(value);
        if (maskIt != combIt->second.end()) {
          const llvm::APInt &mask = maskIt->second;
          if (mask.isZero())
            continue;
          if (!mask.isAllOnes()) {
            gated = true;
            used = mask.getZExtValue();
          }
        }
      }
    }
    const unsigned word = consumer / 64;
    const uint64_t bit = uint64_t{1} << (consumer % 64);
    if (gated) {
      partialOut.push_back(PartialWakeMark{word, bit, used});
    } else if (!fullOut.empty() && fullOut.back().first == word) {
      fullOut.back().second |= bit;
    } else {
      fullOut.emplace_back(word, bit);
    }
  }
}

bool hasMetadataCombFanout(
    Value value, const EmissionSchedule &schedule,
    const llvm::DenseMap<Operation *, unsigned> &combIndices) {
  llvm::SmallVector<std::pair<unsigned, uint64_t>> wordMasks;
  collectFanoutWordMasks(value, schedule, combIndices, wordMasks);
  return !wordMasks.empty();
}

void emitGuardedMetadataCombFanout(llvm::StringRef condition, Value value,
                                   llvm::raw_ostream &os,
                                   const EmissionSchedule &schedule,
                                   const llvm::DenseMap<Operation *, unsigned> &combIndices,
                                   NameTable &nt, llvm::StringRef indent,
                                   bool deferredWake, llvm::StringRef guard) {
  llvm::SmallVector<std::pair<unsigned, uint64_t>> wordMasks;
  collectFanoutWordMasks(value, schedule, combIndices, wordMasks);
  if (wordMasks.empty())
    return;
  const std::string guarded = guard.empty() ? "" : " & " + guard.str();
  if (wordMasks.size() == 1) {
    const auto &wm = wordMasks.front();
    os << indent << "if (" << condition << ") ";
    if (deferredWake)
      os << "_pyc_wake[" << wm.first << "u] |= 0x"
         << llvm::utohexstr(wm.second) << "ull" << guarded << ";\n";
    else
      os << "_pyc_comb_dirty.markWordUnchecked(" << wm.first << "u, 0x"
         << llvm::utohexstr(wm.second) << "ull" << guarded << ");\n";
    return;
  }
  os << indent << "if (" << condition << ") {\n";
  const std::string nestedIndent = indent.str() + "  ";
  emitMetadataCombFanout(value, os, schedule, combIndices, nt,
                         nestedIndent, deferredWake, guard);
  os << indent << "}\n";
}

bool isDirtyDrivenInput(Value input) {
  // A forwarding wire/alias keeps its driver's schedule fanout, so the
  // driver's dirty mark already wakes this consumer.
  while (Value target = getValueCppAliasTarget(input))
    input = target;
  Operation *producer = input.getDefiningOp();
  return producer && isChangeScheduleNode(producer);
}

// Dispatch one run of guarded combs that share a dirty word (member indices
// increasing along the emitted order): skip a clean word with one probe,
// otherwise take the run's lowest set member bit until none is left. Bits at
// or below the dispatched one are dropped for this visit, so each member runs
// at most once per pass, exactly like one test per comb.
// The dispatcher takes the member's dirty bit before calling it.
void emitCombRunDispatch(llvm::ArrayRef<unsigned> combIndices,
                                llvm::StringRef indent,
                                llvm::raw_ostream &os) {
  const unsigned word = combIndices.front() / 64;
  std::uint64_t mask = 0;
  for (unsigned index : combIndices)
    mask |= std::uint64_t{1} << (index % 64);
  const std::string bits = "(_pyc_comb_dirty.word(" + std::to_string(word) +
                           "u) & 0x" + llvm::utohexstr(mask) + "ull) & _pyc_rest";
  os << indent << "if (!_pyc_comb_dirty.wordClean(" << word << "u)) {\n";
  os << indent << "  std::uint64_t _pyc_rest = ~0ull;\n";
  os << indent << "  for (std::uint64_t _pyc_bits = " << bits
     << "; _pyc_bits != 0;\n";
  os << indent << "       _pyc_bits = " << bits << ") {\n";
  os << indent
     << "    _pyc_rest = ~((std::uint64_t{2} << __builtin_ctzll(_pyc_bits)) - 1);\n";
  os << indent << "    switch (__builtin_ctzll(_pyc_bits)) {\n";
  for (unsigned index : combIndices)
    os << indent << "    case " << index % 64 << ": _pyc_comb_dirty.take(" << index
       << "u); eval_comb_" << index << "(); break;\n";
  os << indent << "    }\n";
  os << indent << "  }\n";
  os << indent << "}\n";
}

bool hasDirtyPolledBoundaryInput(pyc::CombOp comb) {
  return llvm::any_of(comb.getInputs(), [](Value input) {
    return !isDirtyDrivenInput(input);
  });
}

// Branchless polls may only assign a plain emitted name (a Wire member or a
// local); dereferences, calls and other side-effecting lvalues stay guarded.
bool isPlainEmittedName(llvm::StringRef name) {
  return !name.empty() &&
         (llvm::isAlpha(name.front()) || name.front() == '_') &&
         llvm::all_of(name, [](char c) {
           return llvm::isAlnum(c) || c == '_';
         });
}

// Emit a call to eval_comb_<idx> guarded by the dirty bit and its boundary
// input snapshots, so an unchanged comb never enters the body.
void emitGuardedCombCall(pyc::CombOp comb, unsigned idx,
                                llvm::StringRef indent, llvm::raw_ostream &os,
                                NameTable &nt) {
  llvm::SmallVector<std::pair<unsigned, Value>> boundary;
  bool allPlain = true;
  for (auto [inputIndex, input] : llvm::enumerate(comb.getInputs())) {
    if (isDirtyDrivenInput(input))
      continue;
    boundary.emplace_back(inputIndex, input);
    allPlain &= isPlainEmittedName(nt.get(input));
  }
  // One OR-reduction condition speculatively checks the dirty bit and every
  // boundary snapshot; only a change updates snapshots and enters the body.
  if (allPlain) {
    const unsigned word = idx / 64;
    const std::uint64_t bit = std::uint64_t{1} << (idx % 64);
    os << indent << "{\n";
    os << indent << "  const std::uint64_t _pyc_comb_guard = (_pyc_comb_dirty.word("
       << word << "u) & 0x" << llvm::utohexstr(bit) << "ull)";
    for (auto [inputIndex, input] : boundary)
      os << " | (_pyc_comb_" << idx << "_input_" << inputIndex << " != "
         << nt.get(input) << ")";
    os << ";\n";
    os << indent << "  if (_pyc_comb_guard != 0) {\n";
    os << indent << "    _pyc_comb_dirty.take(" << idx << "u);\n";
    for (auto [inputIndex, input] : boundary)
      os << indent << "    _pyc_comb_" << idx << "_input_" << inputIndex << " = "
         << nt.get(input) << ";\n";
    os << indent << "    eval_comb_" << idx << "();\n";
    os << indent << "  }\n";
    os << indent << "}\n";
    return;
  }
  os << indent << "{\n";
  os << indent << "  bool _pyc_comb_inputs_changed = _pyc_comb_dirty.take(" << idx
     << "u);\n";
  for (auto [inputIndex, input] : boundary) {
    std::string cacheName = "_pyc_comb_" + std::to_string(idx) + "_input_" +
                            std::to_string(inputIndex);
    if (isPlainEmittedName(nt.get(input))) {
      os << indent << "  _pyc_comb_inputs_changed |= (" << cacheName << " != "
         << nt.get(input) << ");\n";
      os << indent << "  " << cacheName << " = " << nt.get(input) << ";\n";
      continue;
    }
    os << indent << "  if (" << cacheName << " != " << nt.get(input) << ") {\n";
    os << indent << "    " << cacheName << " = " << nt.get(input) << ";\n";
    os << indent << "    _pyc_comb_inputs_changed = true;\n";
    os << indent << "  }\n";
  }
  os << indent << "  if (_pyc_comb_inputs_changed) {\n";
  os << indent << "    eval_comb_" << idx << "();\n";
  os << indent << "  }\n";
  os << indent << "}\n";
}

static void emitLaneMarks(const llvm::SmallVector<LaneMark> &marks,
                          llvm::raw_ostream &os, llvm::StringRef indent,
                          llvm::StringRef guard = {}) {
  const std::string guarded = guard.empty() ? "" : " & " + guard.str();
  for (const LaneMark &m : marks)
    os << indent << m.array << "[" << m.word << "u] |= 0x"
        << llvm::utohexstr(m.mask) << "ull" << guarded << ";\n";
}

static void emitCombResultPublish(
    pyc::CombOp comb, unsigned resultIndex, Value candidate,
    llvm::raw_ostream &os, NameTable &nt, const EmissionSchedule &schedule,
    const llvm::DenseMap<Operation *, unsigned> &combIndices,
    const llvm::SmallVector<LaneMark> *laneMarks,
    unsigned branchThreshold, const CombBitUseInfo &bitUse) {
  Value result = comb.getResult(resultIndex);
  std::string resultName = nt.get(result);
  const std::string &candName = nt.get(candidate);
  llvm::SmallVector<std::pair<unsigned, std::uint64_t>> fanout;
  llvm::SmallVector<PartialWakeMark> partial;
  collectWakeFanoutMarks(result, schedule, combIndices, bitUse, fanout,
                         partial);
  if (!partial.empty()) {
    const bool hasLaneMarks = laneMarks && !laneMarks->empty();
    os << "    {\n";
    os << "      const std::uint64_t _pyc_diff = " << resultName
       << ".value() ^ " << candName << ".value();\n";
    if (!fanout.empty() || hasLaneMarks)
      os << "      const std::uint64_t _pyc_ch = 0 - static_cast<std::uint64_t>("
         << "_pyc_diff != 0);\n";
    os << "      " << resultName << " = " << candName << ";\n";
    emitFanoutWordMasks(fanout, result, os, nt, "      ", false, "_pyc_ch");
    for (const PartialWakeMark &mark : partial) {
      os << "      _pyc_comb_dirty.markWordUnchecked(" << mark.word << "u, (("
         << "0x" << llvm::utohexstr(mark.used) << "ull & _pyc_diff) != 0) ? 0x"
         << llvm::utohexstr(mark.bit) << "ull : 0ull);\n";
    }
    if (hasLaneMarks)
      emitLaneMarks(*laneMarks, os, "      ", "_pyc_ch");
    os << "    }\n";
    return;
  }
  const unsigned markCount =
      static_cast<unsigned>(fanout.size()) +
      (laneMarks ? static_cast<unsigned>(laneMarks->size()) : 0);
  if (markCount == 0) {
    os << "    " << resultName << " = " << candName << ";\n";
    return;
  }
  if (markCount == 1) {
    // One mark: the comparison selects the mask itself, so there is no change
    // mask for the scheduler to defer and spill behind other publishes.
    os << "    ";
    if (!fanout.empty())
      os << "_pyc_comb_dirty.markWordUnchecked(" << fanout.front().first
         << "u, (";
    else
      os << laneMarks->front().array << "[" << laneMarks->front().word
         << "u] |= ((";
    os << resultName << " != " << candName << ") ? 0x"
       << llvm::utohexstr(fanout.empty() ? laneMarks->front().mask
                           : fanout.front().second)
       << "ull : 0ull);\n";
    os << "    " << resultName << " = " << candName << ";\n";
    return;
  }
  if (branchThreshold != 0 && markCount >= branchThreshold) {
    // Branch publish: skip every mark update when the result is unchanged.
    os << "    if (PYC_UNLIKELY(" << resultName << " != " << candName << ")) {\n";
    os << "      " << resultName << " = " << candName << ";\n";
    emitMetadataCombFanout(result, os, schedule, combIndices, nt, "      ", false);
    if (laneMarks)
      emitLaneMarks(*laneMarks, os, "      ");
    os << "    }\n";
    return;
  }
  // Branchless publish: the change mask gates every mark instead of a branch.
  os << "    {\n";
  os << "      const std::uint64_t _pyc_ch = 0 - static_cast<std::uint64_t>("
     << resultName << " != " << candName << ");\n";
  os << "      " << resultName << " = " << candName << ";\n";
  emitFanoutWordMasks(fanout, result, os, nt, "      ", false, "_pyc_ch");
  if (laneMarks)
    emitLaneMarks(*laneMarks, os, "      ", "_pyc_ch");
  os << "    }\n";
}

// Emit the ops inside `block` that `root` depends on and that are not
// emitted yet, producers first, so a value is defined right before first use.
static LogicalResult emitCombCone(
    Value root, Block &block, llvm::DenseSet<Operation *> &emitted,
    llvm::raw_ostream &os, NameTable &nt, CppEmitterPlacementState &placement,
    const llvm::DenseMap<int64_t, llvm::SmallVector<pyc::DelayLineOp>>
        *delayLoopLines,
    llvm::StringRef structName) {
  llvm::SmallVector<std::pair<Operation *, bool>> work;
  auto visit = [&](Value v) {
    Operation *def = v.getDefiningOp();
    if (def && def->getBlock() == &block && !emitted.count(def))
      work.emplace_back(def, false);
  };
  visit(root);
  while (!work.empty()) {
    auto [op, ready] = work.pop_back_val();
    if (emitted.count(op))
      continue;
    if (!ready) {
      work.emplace_back(op, true);
      for (Value in : llvm::reverse(op->getOperands()))
        visit(in);
      continue;
    }
    emitted.insert(op);
    if (failed(emitCombAssign(*op, os, nt, &placement, delayLoopLines,
                              structName)))
      return failure();
  }
  return success();
}

// Collect the ops inside `block` that `root` depends on.
static void collectCombCone(Value root, Block &block,
                            llvm::DenseSet<Operation *> &cone) {
  llvm::SmallVector<Value> work{root};
  while (!work.empty()) {
    Operation *def = work.pop_back_val().getDefiningOp();
    if (!def || def->getBlock() != &block || !cone.insert(def).second)
      continue;
    for (Value in : def->getOperands())
      work.push_back(in);
  }
}

static unsigned coneOverlap(const llvm::DenseSet<Operation *> &a,
                            const llvm::DenseSet<Operation *> &b) {
  const llvm::DenseSet<Operation *> *small = &a, *big = &b;
  if (small->size() > big->size())
    std::swap(small, big);
  unsigned n = 0;
  for (Operation *op : *small)
    n += big->count(op);
  return n;
}

LogicalResult emitCombMethod(pyc::CombOp comb, llvm::raw_ostream &os,
                             NameTable &nt, unsigned idx,
                             const CppEmitterOptions &opts,
                             const EmissionSchedule &schedule,
                             const llvm::DenseMap<Operation *, unsigned> &combIndices,
                             const llvm::DenseMap<int64_t, llvm::SmallVector<pyc::DelayLineOp>> *delayLoopLines,
                             const LaneMarkTable *laneMarks,
                             llvm::StringRef structName,
                             const CombBitUseInfo &bitUse) {
  if (comb.getBody().empty())
    return comb.emitError("pyc.comb must have a non-empty region");

  Block &b = comb.getBody().front();
  if (b.getNumArguments() != comb.getNumOperands())
    return comb.emitError("pyc.comb body block argument count must match inputs");

  // Map region args to the corresponding input values (by name).
  for (auto [i, arg] : llvm::enumerate(b.getArguments()))
    nt.names.try_emplace(arg, nt.get(comb.getInputs()[i]));

  llvm::SmallVector<Operation *> combOps;
  combOps.reserve(b.getOperations().size());
  for (Operation &op : b) {
    if (isa<pyc::YieldOp>(op))
      break;
    combOps.push_back(&op);
  }

  CppEmitterPlacementState placement;
  if (opts.combChunkNodes > 0 && combOps.size() > opts.combChunkNodes) {
    // Placement is always-on: part ownership comes from pyc.cpp.method attrs.
    std::vector<std::pair<std::string, llvm::SmallVector<Operation *>>> parts;
    for (Operation *op : combOps) {
      auto method = op->getAttrOfType<StringAttr>(kCppMethodAttr);
      if (!method)
        return op->emitError("missing pyc.cpp.method; run pyc-cpp-placement before C++ emit");
      if (parts.empty() || parts.back().first != method.getValue())
        parts.emplace_back(method.getValue().str(), llvm::SmallVector<Operation *>());
      parts.back().second.push_back(op);
    }

    std::vector<std::string> partMethods;
    partMethods.reserve(parts.size());
    for (auto &part : parts) {
      const std::string &partName = part.first;
      partMethods.push_back(partName);
      os << "  inline void " << partName << "() {\n";
      placement.beginMethod(partName);
      for (Operation *op : part.second) {
        if (failed(emitCombAssign(*op, os, nt, &placement, delayLoopLines, structName)))
          return failure();
      }
      os << "  }\n\n";
    }

    os << "  inline void eval_comb_" << idx << "() {\n";
    for (const std::string &partName : partMethods)
      os << "    " << partName << "();\n";

    auto y = dyn_cast_or_null<pyc::YieldOp>(b.getTerminator());
    if (!y)
      return comb.emitError("pyc.comb must terminate with pyc.yield");
    if (y.getNumOperands() != comb.getNumResults())
      return comb.emitError("pyc.yield operand count must match pyc.comb results");

    for (auto [i, v] : llvm::enumerate(y.getOperands())) {
      const llvm::SmallVector<LaneMark> *resultMarks = nullptr;
      if (laneMarks) {
        auto it = laneMarks->find({idx, static_cast<unsigned>(i)});
        if (it != laneMarks->end())
          resultMarks = &it->second;
      }
      emitCombResultPublish(comb, static_cast<unsigned>(i), v, os, nt,
                             schedule, combIndices, resultMarks,
                             opts.publishBranchThreshold, bitUse);
    }
    os << "  }\n\n";
    return success();
  }

  std::string methodName = "eval_comb_" + std::to_string(idx);
  os << "  inline void " << methodName << "() {\n";
  placement.beginMethod(methodName);

  auto y = dyn_cast_or_null<pyc::YieldOp>(b.getTerminator());
  if (!y)
    return comb.emitError("pyc.comb must terminate with pyc.yield");
  if (y.getNumOperands() != comb.getNumResults())
    return comb.emitError("pyc.yield operand count must match pyc.comb results");

  // Each result is published right after its cone; live ranges stay short.
  for (Operation *op : combOps)
    for (Value r : op->getResults())
      nt.get(r);
  // Visit the results so that ones sharing cone ops follow each other.
  const unsigned numResults = y.getNumOperands();
  llvm::SmallVector<unsigned> resultOrder(numResults);
  for (unsigned i = 0; i < numResults; ++i)
    resultOrder[i] = i;
  if (numResults > 1 && numResults <= 1024) {
    llvm::SmallVector<llvm::DenseSet<Operation *>> cones(numResults);
    for (auto [i, v] : llvm::enumerate(y.getOperands()))
      collectCombCone(v, b, cones[i]);
    for (unsigned k = 1; k < numResults; ++k) {
      const auto &prev = cones[resultOrder[k - 1]];
      unsigned best = k, bestOverlap = 0;
      for (unsigned i = k; i < numResults; ++i) {
        unsigned overlap = coneOverlap(cones[resultOrder[i]], prev);
        if (overlap > bestOverlap) {
          best = i;
          bestOverlap = overlap;
        }
      }
      std::rotate(resultOrder.begin() + k, resultOrder.begin() + best,
                  resultOrder.begin() + best + 1);
    }
  }
  llvm::DenseSet<Operation *> emitted;
  for (unsigned i : resultOrder) {
    Value v = y.getOperand(i);
    if (failed(emitCombCone(v, b, emitted, os, nt, placement, delayLoopLines,
                            structName)))
      return failure();
    const llvm::SmallVector<LaneMark> *resultMarks = nullptr;
    if (laneMarks) {
      auto it = laneMarks->find({idx, static_cast<unsigned>(i)});
      if (it != laneMarks->end())
        resultMarks = &it->second;
    }
    emitCombResultPublish(comb, static_cast<unsigned>(i), v, os, nt,
                          schedule, combIndices, resultMarks,
                          opts.publishBranchThreshold, bitUse);
  }
  for (Operation *op : combOps) {
    if (emitted.count(op))
      continue;
    if (failed(emitCombAssign(*op, os, nt, &placement, delayLoopLines, structName)))
      return failure();
  }
  os << "  }\n\n";
  return success();
}

} // namespace cpp_emit
} // namespace pyc
