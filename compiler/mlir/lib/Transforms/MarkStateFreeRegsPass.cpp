#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/OpDefinition.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "pyc/Dialect/PYC/PYCOps.h"
#include "pyc/Transforms/Passes.h"
#include "pyc/Transforms/StateOptimization.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;
using namespace pyc;

namespace {

struct StateFreeStats {
  unsigned regs = 0;
  unsigned stateFree = 0;
};

class MarkStateFreeRegs {
public:
  explicit MarkStateFreeRegs(func::FuncOp function) : function(function) {}

  StateFreeStats run() {
    StateFreeStats stats;
    llvm::SmallVector<RegOp> regs;
    function.walk([&](RegOp reg) { regs.push_back(reg); });
    for (RegOp reg : regs) {
      ++stats.regs;
      reg->removeAttr("pyc.state_free");
      if (hasStateSuccessor(reg))
        continue;
      reg->setAttr("pyc.state_free", UnitAttr::get(reg.getContext()));
      ++stats.stateFree;
    }
    return stats;
  }

private:
  static bool writesState(Operation *op) {
    if (isa<InstanceOp, ExtModuleOp>(op))
      return true;
    if (auto mem = dyn_cast<MemoryEffectOpInterface>(op)) {
      SmallVector<MemoryEffects::EffectInstance> effects;
      mem.getEffects(effects);
      return llvm::any_of(effects, [](const MemoryEffects::EffectInstance &e) {
        return isa<MemoryEffects::Write>(e.getEffect());
      });
    }
    return false;
  }

  bool hasStateSuccessor(RegOp reg) {
    llvm::SmallVector<Value> worklist{reg.getQ()};
    llvm::DenseSet<Value> seen;
    while (!worklist.empty()) {
      Value v = worklist.pop_back_val();
      if (!seen.insert(v).second)
        continue;
      for (Operation *user : v.getUsers()) {
        if (auto assign = dyn_cast<AssignOp>(user)) {
          worklist.push_back(assign.getDst());
          continue;
        }
        if (auto alias = dyn_cast<AliasOp>(user)) {
          worklist.push_back(alias.getResult());
          continue;
        }
        if (auto yield = dyn_cast<YieldOp>(user)) {
          if (auto comb = yield->getParentOfType<CombOp>())
            for (auto [i, operand] : llvm::enumerate(yield.getOperands()))
              if (operand == v && i < comb.getNumResults())
                worklist.push_back(comb.getResult(i));
          continue;
        }
        if (writesState(user) && user != reg)
          return true;
        for (Value r : user->getResults())
          worklist.push_back(r);
      }
    }
    return false;
  }

  func::FuncOp function;
};

struct MarkStateFreeRegsPass
    : public PassWrapper<MarkStateFreeRegsPass, OperationPass<func::FuncOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MarkStateFreeRegsPass)

  StringRef getArgument() const override { return "pyc-mark-state-free-regs"; }
  StringRef getDescription() const override {
    return "Mark registers whose direct and indirect successors "
           "contain no state component";
  }

  void runOnOperation() override {
    StateFreeStats stats = MarkStateFreeRegs(getOperation()).run();
    pyc::setI64Attr(getOperation(), "pyc.stats.state_free_regs", stats.stateFree);
  }
};

} // namespace pyc

std::unique_ptr<::mlir::Pass> pyc::createMarkStateFreeRegsPass() {
  return std::make_unique<MarkStateFreeRegsPass>();
}

static PassRegistration<MarkStateFreeRegsPass> markStateFreeRegsPass;
