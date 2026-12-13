// Gate for --flatten: state ops take part in state-loop grouping, so they must
// keep the module they came from. Losing `pyc.origin` silently re-groups loops
// across former module boundaries.

#include "pyc/Transforms/Passes.h"

#include "pyc/Dialect/PYC/PYCOps.h"

#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/StringSet.h"

using namespace mlir;

namespace pyc {
namespace {

constexpr llvm::StringLiteral kOrigin = "pyc.origin";
constexpr llvm::StringLiteral kFlattenOrigins = "pyc.flatten.origins";

struct CheckFlattenOriginPass
    : public PassWrapper<CheckFlattenOriginPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(CheckFlattenOriginPass)

  StringRef getArgument() const override { return "pyc-check-flatten-origin"; }
  StringRef getDescription() const override {
    return "Verify flattened state ops keep the module they came from";
  }

  void runOnOperation() override {
    ModuleOp mod = getOperation();
    auto recorded = mod->getAttrOfType<ArrayAttr>(kFlattenOrigins);
    if (!recorded)
      return; // Hierarchical IR: loop grouping has module boundaries already.

    llvm::StringSet<> allowed;
    for (Attribute attr : recorded)
      if (auto name = dyn_cast<StringAttr>(attr))
        allowed.insert(name.getValue());

    for (func::FuncOp f : mod.getOps<func::FuncOp>())
      allowed.insert(f.getSymName());

    for (func::FuncOp f : mod.getOps<func::FuncOp>()) {
      if (f.getBody().empty())
        continue;
      bool ok = true;
      f.walk([&](Operation *op) {
        if (!isa<pyc::RegOp, pyc::DelayLineOp>(op))
          return;
        auto origin = op->getAttrOfType<StringAttr>(kOrigin);
        if (!origin) {
          op->emitError("[PYC994] state op takes part in loop grouping but "
                        "lost `pyc.origin` after flattening");
          ok = false;
          return;
        }
        if (!allowed.count(origin.getValue())) {
          op->emitError() << "[PYC995] unknown `pyc.origin` \""
                          << origin.getValue()
                          << "\" (no module recorded by flatten)";
          ok = false;
        }
      });
      if (!ok) {
        signalPassFailure();
        return;
      }
    }
  }
};

} // namespace

std::unique_ptr<mlir::Pass> createCheckFlattenOriginPass() {
  return std::make_unique<CheckFlattenOriginPass>();
}

static PassRegistration<CheckFlattenOriginPass> pass;

} // namespace pyc
