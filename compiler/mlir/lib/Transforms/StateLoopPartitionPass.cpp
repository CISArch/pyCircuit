// Partition pyc.reg and pyc.delay_line ops into per-clock state loops.
// Before the ids are assigned, a delay line with a signal enable is expanded
// into its register chain and a register's signal enable is folded into its
// data input, so every state commits on each edge and holds through its data.
// Each op then gets `pyc.loop_id = <i>` (loops are numbered densely per
// function, one per equivalent-clock domain); the function gets
// `pyc.stats.loop_groups` / `pyc.stats.loop_lanes`. The C++ emitter lowers
// each loop into one pyc::cpp::RegLoop / DelayLoop member and one generated
// update loop instead of per-object expansions.
//
// Equivalence of clock SSA values resolves clk aliases, so a loop is exactly
// the set of state ops that could share one edge check.

#include "pyc/Transforms/Passes.h"
#include "pyc/Transforms/StateOptimization.h"

#include "pyc/Dialect/PYC/PYCOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>

using namespace mlir;

namespace pyc {
namespace {

constexpr llvm::StringLiteral kLoopId = "pyc.loop_id";
constexpr llvm::StringLiteral kLoopGroups = "pyc.stats.loop_groups";
constexpr llvm::StringLiteral kLoopLanes = "pyc.stats.loop_lanes";
constexpr llvm::StringLiteral kEnableFolded = "pyc.stats.reg_enable_folded";
constexpr llvm::StringLiteral kDelayExpanded = "pyc.stats.delay_line_expanded";
constexpr llvm::StringLiteral kHoldFolded = "pyc.state_hold_folded";

// Looks through aliases and single-driver wires.
static Value resolve(Value value) {
  llvm::SmallPtrSet<Operation *, 8> seen;
  while (value) {
    Operation *def = value.getDefiningOp();
    if (!def || !seen.insert(def).second)
      return value;
    if (auto alias = dyn_cast<pyc::AliasOp>(def)) {
      value = alias.getIn();
      continue;
    }
    if (!isa<pyc::WireOp>(def))
      return value;
    Value src;
    unsigned drivers = 0;
    for (Operation *user : value.getUsers()) {
      auto assign = dyn_cast<pyc::AssignOp>(user);
      if (!assign || assign.getDst() != value)
        continue;
      src = assign.getSrc();
      ++drivers;
    }
    if (drivers != 1)
      return value;
    value = src;
  }
  return value;
}

static bool isEnabledAlways(Value en) {
  en = resolve(en);
  llvm::APInt bits;
  if (auto constant = en.getDefiningOp<pyc::ConstantOp>())
    bits = constant.getValueAttr().getValue();
  else if (auto constant = en.getDefiningOp<arith::ConstantOp>()) {
    auto integer = dyn_cast<IntegerAttr>(constant.getValue());
    if (!integer)
      return false;
    bits = integer.getValue();
  } else {
    return false;
  }
  return bits.isOne();
}

// next' = en ? next : q: the register keeps its enable operand for observers
// while the hold moves into the data path.
static void foldEnable(pyc::RegOp reg) {
  const Type type = reg.getNext().getType();
  OpBuilder before(reg);
  Value hold = before.create<pyc::WireOp>(reg.getLoc(), type);
  OpBuilder after(reg.getOperation());
  after.setInsertionPointAfter(reg.getOperation());
  Value mux = after.create<pyc::MuxOp>(reg.getLoc(), type, reg.getEn(),
                                      reg.getNext(), reg.getQ());
  after.create<pyc::AssignOp>(reg.getLoc(), hold, mux);
  reg.getNextMutable().set(hold);
}

// A delay line is a chain of registers sharing control; with a signal enable
// the chain is restored so each stage folds its own hold.
static void expandDelayLine(pyc::DelayLineOp line) {
  OpBuilder builder(line);
  const Type type = line.getQ().getType();
  llvm::SmallVector<pyc::RegOp> stages;
  Value next = line.getNext();
  for (int64_t k = 0, depth = *line.getDepth(); k < depth; ++k) {
    auto stage = builder.create<pyc::RegOp>(
        line.getLoc(), type, line.getClk(), line.getRst(), line.getEn(), next,
        line.getInit());
    stages.push_back(stage);
    next = stage.getQ();
  }
  // Tap depth d is the stage d edges behind the input.
  for (Operation *user :
       llvm::make_early_inc_range(line.getQ().getUsers())) {
    auto tap = dyn_cast<pyc::DelayTapOp>(user);
    if (!tap)
      continue;
    Value stage = stages[static_cast<std::size_t>(*tap.getDepth() - 1)].getQ();
    remapStateOpIdentity(builder, tap, stage);
    tap.getTap().replaceAllUsesWith(stage);
    tap.erase();
  }
  Value tail = stages.back().getQ();
  remapStateOpIdentity(builder, line, tail);
  line.getQ().replaceAllUsesWith(tail);
  line.erase();
}

struct StateLoopPartitionPass
    : public PassWrapper<StateLoopPartitionPass, OperationPass<func::FuncOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(StateLoopPartitionPass)

  StateLoopPartitionPass() = default;
  explicit StateLoopPartitionPass(bool partition) : partition_(partition) {}
  StateLoopPartitionPass(const StateLoopPartitionPass &other)
      : PassWrapper(other), partition_(other.partition_) {}

  StringRef getArgument() const override { return "pyc-state-loop-partition"; }
  StringRef getDescription() const override {
    return "Fold state enables into data, then group state per clock domain "
           "into state-loop ids";
  }

  void runOnOperation() override {
    func::FuncOp function = getOperation();

    llvm::SmallVector<pyc::RegOp> regs;
    llvm::SmallVector<pyc::DelayLineOp> delays;
    auto collect = [&] {
      regs.clear();
      delays.clear();
      function.walk([&](Operation *op) {
        if (auto reg = dyn_cast<pyc::RegOp>(op))
          regs.push_back(reg);
        else if (auto delay = dyn_cast<pyc::DelayLineOp>(op))
          delays.push_back(delay);
      });
    };

    if (!function->hasAttr(kHoldFolded)) {
      collect();
      int64_t expanded = 0;
      for (pyc::DelayLineOp delay : delays) {
        if (isEnabledAlways(delay.getEn()))
          continue;
        expandDelayLine(delay);
        ++expanded;
      }
     // Deterministic order: block layout.
      collect();
     int64_t folded = 0;
      for (pyc::RegOp reg : regs) {
        if (isEnabledAlways(reg.getEn()))
          continue;
        foldEnable(reg);
        ++folded;
      }
      setI64Attr(function, kEnableFolded, folded);
      setI64Attr(function, kDelayExpanded, expanded);
      function->setAttr(kHoldFolded, UnitAttr::get(function.getContext()));
    }

    if (!partition_)
      return;

    // Regs and scalar delay_lines whose clk resolves to equivalent values
    // share a loop. Reset stays per-lane (read per loop in the emitter); the
    // emitter further splits regs by (id, fused) and delay lanes by
    // (id, depth), since both loops are width-erased and delay lanes carry
    // per-lane depth.
    // Deterministic order: block layout.
    collect();
    std::sort(regs.begin(), regs.end(), [](pyc::RegOp a, pyc::RegOp b) {
      return a->isBeforeInBlock(b);
    });
    std::sort(delays.begin(), delays.end(), [](pyc::DelayLineOp a, pyc::DelayLineOp b) {
      return a->isBeforeInBlock(b);
    });
    if (regs.empty() && delays.empty()) {
      setI64Attr(function, kLoopGroups, 0);
      setI64Attr(function, kLoopLanes, 0);
      return;
    }

    llvm::DenseMap<Value, int64_t> clkToLoop;
    int64_t nextLoop = 0;
    auto resolveLoop = [&](Value clk) -> int64_t {
      auto it = clkToLoop.find(clk);
      if (it != clkToLoop.end())
        return it->second;
      Value canonical = clk;
      if (auto *def = clk.getDefiningOp())
        if (isa<pyc::AliasOp>(def))
          canonical = def->getOperand(0);
      auto cit = clkToLoop.find(canonical);
      if (cit != clkToLoop.end()) {
        const int64_t id = cit->second;  // insertion below may rehash
        clkToLoop[clk] = id;
        return id;
      }
      const int64_t id = nextLoop++;
      clkToLoop[canonical] = id;
      clkToLoop[clk] = id;
      return id;
    };

    int64_t lanes = 0;
    for (pyc::RegOp reg : regs) {
      const int64_t loopId = resolveLoop(reg.getClk());
      reg->setAttr(kLoopId,
                   IntegerAttr::get(IntegerType::get(reg->getContext(), 64),
                                    loopId));
      ++lanes;
    }
    for (pyc::DelayLineOp delay : delays) {
      const int64_t loopId = resolveLoop(delay.getClk());
      delay->setAttr(kLoopId,
                     IntegerAttr::get(IntegerType::get(delay->getContext(), 64),
                                      loopId));
      ++lanes;
    }

    setI64Attr(function, kLoopGroups, nextLoop);
    setI64Attr(function, kLoopLanes, lanes);
  }

  bool partition_ = true;
};

} // namespace

std::unique_ptr<::mlir::Pass> createStateLoopPartitionPass(bool partition) {
  return std::make_unique<StateLoopPartitionPass>(partition);
}

namespace {
static PassRegistration<StateLoopPartitionPass> pass;
} // namespace

} // namespace pyc
