#include "pyc/Transforms/Passes.h"
#include "pyc/Transforms/StateOptimization.h"
#include "pyc/Dialect/PYC/PYCOps.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Dominance.h"
#include <cstdlib>
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/Builders.h"
#include "mlir/Pass/Pass.h"

#include <optional>

namespace pyc {
using namespace mlir;

namespace {

struct LiftStats {
  unsigned lifted = 0;
};

class LiftRegEnable {
public:
  explicit LiftRegEnable(func::FuncOp function) : function(function) {}

  LiftStats run() {
    LiftStats stats;
    OpBuilder b(function.getContext());
    DominanceInfo dominance(function);
    function.walk([&](pyc::RegOp reg) {
      if (reg.getEn())
        return;
      if (const char *lim = getenv("PYC_LIFT_LIMIT"))
        if (stats.lifted >= unsigned(atoi(lim)))
          return;
      // A hold multiplexer fused into a comb: the comb yields the data arm
      // as one more result, so fusion stays as it was and the register reads
      // the data and the enable instead of the multiplexer.
      {
        Value produced = reg.getNext();
        for (unsigned hop = 0; hop < 16; ++hop) {
          if (auto alias = produced.getDefiningOp<pyc::AliasOp>()) {
            produced = alias.getIn();
            continue;
          }
          auto wire = produced.getDefiningOp<pyc::WireOp>();
          if (!wire)
            break;
          pyc::AssignOp driver;
          for (Operation *user : wire.getResult().getUsers())
            if (auto assign = dyn_cast<pyc::AssignOp>(user)) {
              if (driver) {
                driver = pyc::AssignOp();
                break;
              }
              driver = assign;
            }
          if (!driver)
            break;
          produced = driver.getSrc();
        }
        auto comb = produced.getDefiningOp<pyc::CombOp>();
        if (comb) {
          auto result = dyn_cast<OpResult>(produced);
          auto yield = cast<pyc::YieldOp>(comb.getBody().front().getTerminator());
          Value y = result ? yield.getOperand(result.getResultNumber()) : Value();
          while (auto alias = y.getDefiningOp<pyc::AliasOp>())
            y = alias.getIn();
          auto mux = y.getDefiningOp<pyc::MuxOp>();
          if (!mux)
            return;
          Value q = reg.getQ();
          auto same = [&](Value v) {
            if (auto arg = dyn_cast<BlockArgument>(v))
              v = comb.getOperand(arg.getArgNumber());
            for (unsigned hop = 0; hop < 16; ++hop) {
              if (auto alias = v.getDefiningOp<pyc::AliasOp>()) {
                v = alias.getIn();
                continue;
              }
              auto wire = v.getDefiningOp<pyc::WireOp>();
              if (!wire)
                break;
              pyc::AssignOp driver;
              for (Operation *user : wire.getResult().getUsers())
                if (auto assign = dyn_cast<pyc::AssignOp>(user))
                  driver = assign;
              if (!driver)
                break;
              v = driver.getSrc();
            }
            return v == q;
          };
          Value sel = mux.getSel();
          const bool holdOnTrue = same(mux.getA());
          const bool holdOnFalse = same(mux.getB());
          if (holdOnTrue == holdOnFalse)
            return;
          if (auto selArg = dyn_cast<BlockArgument>(sel)) {
            Value en = comb.getOperand(selArg.getArgNumber());
            if (holdOnTrue) {
              b.setInsertionPoint(reg);
              Value late = b.create<pyc::WireOp>(reg.getLoc(), en.getType());
              b.setInsertionPointAfter(comb);
              Value neg = b.create<pyc::NotOp>(reg.getLoc(), en);
              b.create<pyc::AssignOp>(reg.getLoc(), late, neg);
              en = late;
            } else if (!dominance.dominates(en, reg)) {
              b.setInsertionPoint(reg);
              Value late = b.create<pyc::WireOp>(reg.getLoc(), en.getType());
              b.setInsertionPointAfter(comb);
              b.create<pyc::AssignOp>(reg.getLoc(), late, en);
              en = late;
            }
            b.setInsertionPoint(reg);
            reg->insertOperands(reg->getNumOperands(), en);
            reg->setAttr("pyc.lift.hold_mux", UnitAttr::get(reg.getContext()));
            ++stats.lifted;
          }
          return;
        }
      }
      std::optional<pyc::HoldMux> hold = pyc::matchHoldMux(reg);
      if (!hold)
        return;
      Value data = hold->data();
      Value en = hold->sel();
      b.setInsertionPoint(reg);
      Value late = nullptr;
      if (!dominance.dominates(en, reg))
        late = b.create<pyc::WireOp>(reg.getLoc(), en.getType());
      if (Operation *enDef = en.getDefiningOp())
        b.setInsertionPointAfter(enDef);
      if (hold->holdWhenTrue)
        en = b.create<pyc::NotOp>(reg.getLoc(), en);
      if (late) {
        b.create<pyc::AssignOp>(reg.getLoc(), late, en);
        en = late;
      }
      Value next = reg.getNext();
      Value driven = next;
      while (auto alias = driven.getDefiningOp<pyc::AliasOp>())
        driven = alias.getIn();
      if (auto wire = driven.getDefiningOp<pyc::WireOp>()) {
        bool rewired = false;
        for (Operation *user : wire.getResult().getUsers()) {
          auto assign = dyn_cast<pyc::AssignOp>(user);
          if (!assign || resolveStateWire(assign.getSrc()) != hold->mux.getResult())
            continue;
          assign.getSrcMutable().assign(data);
          rewired = true;
        }
        if (!rewired)
          return;
      } else if (dominance.dominates(data, reg)) {
        reg.getNextMutable().assign(data);
      } else {
        b.setInsertionPoint(reg);
        Value wire = b.create<pyc::WireOp>(reg.getLoc(), data.getType());
        reg.getNextMutable().assign(wire);
        Operation *dataDef = data.getDefiningOp();
        if (dataDef)
          b.setInsertionPointAfter(dataDef);
        b.create<pyc::AssignOp>(reg.getLoc(), wire, data);
      }
      b.setInsertionPoint(reg);
      reg->insertOperands(reg->getNumOperands(), en);
      ++stats.lifted;
    });
    return stats;
  }

private:
  func::FuncOp function;
};

} // namespace

struct LiftRegEnablePass
    : public PassWrapper<LiftRegEnablePass, OperationPass<func::FuncOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LiftRegEnablePass)

  StringRef getArgument() const override { return "pyc-lift-reg-enable"; }
  StringRef getDescription() const override {
    return "Move a register's hold multiplexer into its optional enable "
           "operand";
  }

  void runOnOperation() override {
    LiftStats stats = LiftRegEnable(getOperation()).run();
    pyc::setI64Attr(getOperation(), "pyc.stats.lift_reg_enable_lifted", stats.lifted);
  }
};

std::unique_ptr<::mlir::Pass> createLiftRegEnablePass() {
  return std::make_unique<LiftRegEnablePass>();
}

static PassRegistration<LiftRegEnablePass> liftRegEnablePass;

} // namespace pyc
