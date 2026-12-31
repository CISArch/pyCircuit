#include "CppEmitterImpl.h"

using namespace mlir;

namespace pyc {
namespace cpp_emit {

void CppFuncEmitter::emitInstanceEvalWithCache(const InstInfo &ii,
                                               llvm::StringRef indent,
                                               llvm::StringRef changedAnyVar) {
  auto it = instIndex.find(const_cast<pyc::InstanceOp &>(ii.op).getOperation());
  if (it == instIndex.end())
    return;
  // Also called from eval_comb_pass(), which runs before the helper
  // names are collected; the helper's name is its instance index.
  std::string helperName = "eval_instance_cached_" + std::to_string(it->second);
  if (parallelInstances) {
    // Sequential call site of a wake-deferring helper: buffer the fanout
    // words, then merge them into the shared dirty set in order.
    os << indent << "{\n";
    os << indent << "  std::uint64_t _pyc_wake[" << wakeWords << "] = {};\n";
    if (!changedAnyVar.empty())
      os << indent << "  if (" << helperName << "(_pyc_wake)) " << changedAnyVar << " = true;\n";
    else
      os << indent << "  " << helperName << "(_pyc_wake);\n";
    if (!combs.empty()) {
      os << indent << "  for (unsigned _pyc_w = 0; _pyc_w < " << wakeWords << "u; ++_pyc_w)\n";
      os << indent << "    if (_pyc_wake[_pyc_w]) _pyc_comb_dirty.markWordUnchecked(_pyc_w, _pyc_wake[_pyc_w]);\n";
    }
    os << indent << "}\n";
  } else if (!changedAnyVar.empty()) {
    os << indent << "if (" << helperName << "()) " << changedAnyVar << " = true;\n";
  } else {
    os << indent << helperName << "();\n";
  }
}

void CppFuncEmitter::emitPrimitiveOutputSnapshots(llvm::ArrayRef<mlir::Value> outputs,
                                                  llvm::StringRef indent,
                                                  llvm::StringRef prefix) {
  // Primitive APIs update bound output wires by reference. Snapshot
  // those values around the existing cache/eval path so dirty fanout is
  // based on semantic output changes, while fallback convergence remains
  // conservatively driven by the primitive input cache.
  for (auto [i, output] : llvm::enumerate(outputs))
    if (hasMetadataCombFanout(output, *schedule, combIndex))
      os << indent << "const auto " << prefix << "_" << i << " = "
         << nt.get(output) << ";\n";
}

void CppFuncEmitter::emitPrimitiveOutputWake(llvm::ArrayRef<mlir::Value> outputs,
                                             llvm::StringRef indent,
                                             llvm::StringRef prefix) {
  for (auto [i, output] : llvm::enumerate(outputs))
    emitGuardedMetadataCombFanout(
        std::string(prefix.str()) + "_" + std::to_string(i) + " != " +
            nt.get(output),
        output, os, *schedule, combIndex, nt, indent);
}

void CppFuncEmitter::emitFifoEvalWithCache(pyc::FifoOp fifo,
                                           llvm::StringRef indent,
                                           llvm::StringRef changedAnyVar) {
  std::string instName = nt.get(fifo.getInReady()) + "_inst";
  std::string changedFlag = instName + "_eval_cache_changed";
  std::string inValid = nt.get(fifo.getInValid());
  std::string inData = nt.get(fifo.getInData());
  std::string outReady = nt.get(fifo.getOutReady());
  unsigned dataW = bitWidth(fifo.getInData().getType());
  llvm::SmallVector<Value> outputs{fifo.getInReady(), fifo.getOutValid(),
                                   fifo.getOutData()};
  std::string outputSnapshot = "_pyc_" + instName + "_output_before";
  emitPrimitiveOutputSnapshots(outputs, indent, outputSnapshot);
  os << indent << "#ifdef PYC_DISABLE_PRIMITIVE_EVAL_CACHE\n";
  os << indent << instName << ".eval();\n";
  if (!changedAnyVar.empty())
    os << indent << changedAnyVar << " = true;\n";
  os << indent << "#else\n";
  os << indent << "#ifndef PYC_DISABLE_VERSIONED_INPUT_CACHE\n";
  os << indent << "bool " << changedFlag << " = !" << instName << "_eval_cache_valid;\n";
  os << indent << "if (" << instName << "_eval_cache_valid) {\n";
  os << indent << "  std::uint64_t _pyc_fp_v = static_cast<std::uint64_t>(" << inValid << ".value());\n";
  os << indent << "  if (" << instName << "_eval_cache_in_valid_fp != _pyc_fp_v) {\n";
  os << indent << "    " << instName << "_eval_cache_in_valid_fp = _pyc_fp_v;\n";
  os << indent << "    " << instName << "_eval_cache_in_valid = " << inValid << ";\n";
  os << indent << "    ++" << instName << "_eval_cache_in_valid_ver;\n";
  os << indent << "  }\n";
  if (dataW <= 64) {
    os << indent << "  std::uint64_t _pyc_fp_d = static_cast<std::uint64_t>(" << inData << ".value());\n";
    os << indent << "  if (" << instName << "_eval_cache_in_data_fp != _pyc_fp_d) {\n";
    os << indent << "    " << instName << "_eval_cache_in_data_fp = _pyc_fp_d;\n";
    os << indent << "    " << instName << "_eval_cache_in_data = " << inData << ";\n";
    os << indent << "    ++" << instName << "_eval_cache_in_data_ver;\n";
    os << indent << "  }\n";
  } else {
    os << indent << "  if (" << instName << "_eval_cache_in_data != " << inData << ") {\n";
    os << indent << "    " << instName << "_eval_cache_in_data = " << inData << ";\n";
    os << indent << "    ++" << instName << "_eval_cache_in_data_ver;\n";
    os << indent << "  }\n";
  }
  os << indent << "  std::uint64_t _pyc_fp_r = static_cast<std::uint64_t>(" << outReady << ".value());\n";
  os << indent << "  if (" << instName << "_eval_cache_out_ready_fp != _pyc_fp_r) {\n";
  os << indent << "    " << instName << "_eval_cache_out_ready_fp = _pyc_fp_r;\n";
  os << indent << "    " << instName << "_eval_cache_out_ready = " << outReady << ";\n";
  os << indent << "    ++" << instName << "_eval_cache_out_ready_ver;\n";
  os << indent << "  }\n";
  os << indent << "} else {\n";
  os << indent << "  " << instName << "_eval_cache_in_valid = " << inValid << ";\n";
  os << indent << "  " << instName << "_eval_cache_in_valid_fp = static_cast<std::uint64_t>(" << inValid << ".value());\n";
  os << indent << "  ++" << instName << "_eval_cache_in_valid_ver;\n";
  os << indent << "  " << instName << "_eval_cache_in_data = " << inData << ";\n";
  if (dataW <= 64)
    os << indent << "  " << instName << "_eval_cache_in_data_fp = static_cast<std::uint64_t>(" << inData << ".value());\n";
  os << indent << "  ++" << instName << "_eval_cache_in_data_ver;\n";
  os << indent << "  " << instName << "_eval_cache_out_ready = " << outReady << ";\n";
  os << indent << "  " << instName << "_eval_cache_out_ready_fp = static_cast<std::uint64_t>(" << outReady
     << ".value());\n";
  os << indent << "  ++" << instName << "_eval_cache_out_ready_ver;\n";
  os << indent << "}\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_valid_seen_ver != " << instName
     << "_eval_cache_in_valid_ver)) " << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_data_seen_ver != " << instName
     << "_eval_cache_in_data_ver)) " << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_out_ready_seen_ver != " << instName
     << "_eval_cache_out_ready_ver)) " << changedFlag << " = true;\n";
  os << indent << instName << "_eval_cache_in_valid_seen_ver = " << instName << "_eval_cache_in_valid_ver;\n";
  os << indent << instName << "_eval_cache_in_data_seen_ver = " << instName << "_eval_cache_in_data_ver;\n";
  os << indent << instName << "_eval_cache_out_ready_seen_ver = " << instName << "_eval_cache_out_ready_ver;\n";
  os << indent << "#else\n";
  os << indent << "bool " << changedFlag << " = !" << instName << "_eval_cache_valid;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_valid != " << inValid << ")) "
     << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_data != " << inData << ")) "
     << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_out_ready != " << outReady
     << ")) " << changedFlag << " = true;\n";
  os << indent << "#endif\n";
  os << indent << "if (" << changedFlag << ") " << instName << ".eval();\n";
  if (!changedAnyVar.empty())
    os << indent << "if (" << changedFlag << ") " << changedAnyVar << " = true;\n";
  os << indent << "#ifdef PYC_DISABLE_VERSIONED_INPUT_CACHE\n";
  os << indent << "if (" << changedFlag << ") {\n";
  os << indent << "  " << instName << "_eval_cache_in_valid = " << inValid << ";\n";
  os << indent << "  " << instName << "_eval_cache_in_data = " << inData << ";\n";
  os << indent << "  " << instName << "_eval_cache_out_ready = " << outReady << ";\n";
  os << indent << "}\n";
  os << indent << "#endif\n";
  os << indent << instName << "_eval_cache_valid = true;\n";
  os << indent << "#endif\n";
  emitPrimitiveOutputWake(outputs, indent, outputSnapshot);
}

void CppFuncEmitter::emitAsyncFifoEvalWithCache(pyc::AsyncFifoOp fifo,
                                                llvm::StringRef indent,
                                                llvm::StringRef changedAnyVar) {
  std::string instName = nt.get(fifo.getInReady()) + "_inst";
  std::string changedFlag = instName + "_eval_cache_changed";
  std::string inRst = nt.get(fifo.getInRst());
  std::string outRst = nt.get(fifo.getOutRst());
  std::string inValid = nt.get(fifo.getInValid());
  std::string inData = nt.get(fifo.getInData());
  std::string outReady = nt.get(fifo.getOutReady());
  llvm::SmallVector<Value> outputs{fifo.getInReady(), fifo.getOutValid(),
                                   fifo.getOutData()};
  std::string outputSnapshot = "_pyc_" + instName + "_output_before";
  emitPrimitiveOutputSnapshots(outputs, indent, outputSnapshot);
  os << indent << "#ifdef PYC_DISABLE_PRIMITIVE_EVAL_CACHE\n";
  os << indent << instName << ".eval();\n";
  if (!changedAnyVar.empty())
    os << indent << changedAnyVar << " = true;\n";
  os << indent << "#else\n";
  os << indent << "bool " << changedFlag << " = !" << instName << "_eval_cache_valid;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_rst != " << inRst << ")) "
     << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_out_rst != " << outRst << ")) "
     << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_valid != " << inValid
     << ")) " << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_in_data != " << inData
     << ")) " << changedFlag << " = true;\n";
  os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_out_ready != " << outReady
     << ")) " << changedFlag << " = true;\n";
  os << indent << "if (" << changedFlag << ") " << instName << ".eval();\n";
  if (!changedAnyVar.empty())
    os << indent << "if (" << changedFlag << ") " << changedAnyVar << " = true;\n";
  os << indent << "if (" << changedFlag << ") {\n";
  os << indent << "  " << instName << "_eval_cache_in_rst = " << inRst << ";\n";
  os << indent << "  " << instName << "_eval_cache_out_rst = " << outRst << ";\n";
  os << indent << "  " << instName << "_eval_cache_in_valid = " << inValid << ";\n";
  os << indent << "  " << instName << "_eval_cache_in_data = " << inData << ";\n";
  os << indent << "  " << instName << "_eval_cache_out_ready = " << outReady << ";\n";
  os << indent << "}\n";
  os << indent << instName << "_eval_cache_valid = true;\n";
  os << indent << "#endif\n";
  emitPrimitiveOutputWake(outputs, indent, outputSnapshot);
}

void CppFuncEmitter::emitAsyncMemEvalWithCache(pyc::AsyncMemNMOp mem,
                                               llvm::StringRef indent,
                                               llvm::StringRef changedAnyVar) {
  std::string instName = asyncMemNMInstName.lookup(mem.getOperation());
  std::string changedFlag = instName + "_eval_cache_changed";
  llvm::SmallVector<Value> outputs(mem.getRdatas().begin(), mem.getRdatas().end());
  std::string outputSnapshot = "_pyc_" + instName + "_output_before";
  emitPrimitiveOutputSnapshots(outputs, indent, outputSnapshot);
  os << indent << "#ifdef PYC_DISABLE_PRIMITIVE_EVAL_CACHE\n";
  os << indent << instName << "->eval();\n";
  if (!changedAnyVar.empty())
    os << indent << changedAnyVar << " = true;\n";
  os << indent << "#else\n";
  os << indent << "bool " << changedFlag << " = !" << instName << "_eval_cache_valid;\n";
  for (unsigned k = 0; k < mem.getRens().size(); ++k) {
    os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_ren" << k
       << " != " << nt.get(mem.getRens()[k]) << ")) " << changedFlag << " = true;\n";
    os << indent << "if (!" << changedFlag << " && (" << instName << "_eval_cache_raddr" << k
       << " != " << nt.get(mem.getRaddrs()[k]) << ")) " << changedFlag << " = true;\n";
  }
  os << indent << "if (" << changedFlag << ") " << instName << "->eval();\n";
  if (!changedAnyVar.empty())
    os << indent << "if (" << changedFlag << ") " << changedAnyVar << " = true;\n";
  os << indent << "if (" << changedFlag << ") {\n";
  for (unsigned k = 0; k < mem.getRens().size(); ++k) {
    os << indent << "  " << instName << "_eval_cache_ren" << k << " = " << nt.get(mem.getRens()[k]) << ";\n";
    os << indent << "  " << instName << "_eval_cache_raddr" << k << " = " << nt.get(mem.getRaddrs()[k]) << ";\n";
  }
  os << indent << "}\n";
  os << indent << instName << "_eval_cache_valid = true;\n";
  os << indent << "#endif\n";
  emitPrimitiveOutputWake(outputs, indent, outputSnapshot);
}

llvm::SmallVector<std::pair<unsigned, Value>>
CppFuncEmitter::primEvalInputs(Operation *op) {
  llvm::SmallVector<std::pair<unsigned, Value>> inputs;
  auto add = [&](Value v) {
    inputs.emplace_back(static_cast<unsigned>(inputs.size()), v);
  };
  if (auto fifo = dyn_cast<pyc::FifoOp>(op)) {
    add(fifo.getInValid());
    add(fifo.getInData());
    add(fifo.getOutReady());
  } else if (auto fifo = dyn_cast<pyc::AsyncFifoOp>(op)) {
    add(fifo.getInRst());
    add(fifo.getOutRst());
    add(fifo.getInValid());
    add(fifo.getInData());
    add(fifo.getOutReady());
  } else if (auto mem = dyn_cast<pyc::AsyncMemNMOp>(op)) {
    for (unsigned k = 0; k < mem.getRens().size(); ++k) {
      add(mem.getRens()[k]);
      add(mem.getRaddrs()[k]);
    }
  } else if (auto inst = dyn_cast<pyc::InstanceOp>(op)) {
    const InstInfo &ii = instInfos[instIndex.lookup(inst.getOperation())];
    for (unsigned i = 0; i < inst.getNumOperands(); ++i)
      if (!(i < ii.clockOnlyIn.size() && ii.clockOnlyIn[i]))
        add(inst.getOperand(i));
  }
  return inputs;
}

// Dirty-bit triggered evaluation of one eval primitive, mirroring
// emitGuardedCombCall: the dirty bit (set by the fanout of every producer
// the schedule covers) or a changed boundary snapshot (module input or
// constant, which no dirty bit covers) runs the primitive; its outputs are
// published with the same wake marks as the cache path, so downstream
// combs and primitives are marked from output changes only.
void CppFuncEmitter::emitPrimDirtyEval(Operation *op, llvm::StringRef indent) {
  auto it = combIndex.find(op);
  if (it == combIndex.end())
    return; // Full-topo path: the primitive has no dirty bit.
  const unsigned k = it->second;

  llvm::SmallVector<std::pair<unsigned, Value>> boundary;
  bool allPlain = true;
  for (auto [i, input] : primEvalInputs(op))
    if (!isDirtyDrivenInput(input)) {
      boundary.emplace_back(i, input);
      allPlain &= isPlainEmittedName(nt.get(input));
    }
  auto snap = [&](unsigned i) {
    return "_pyc_prim_" + std::to_string(k) + "_input_" + std::to_string(i);
  };
  const unsigned word = k / 64;
  const std::uint64_t bit = std::uint64_t{1} << (k % 64);

  const InstInfo *ii = nullptr;
  if (auto inst = dyn_cast<pyc::InstanceOp>(op)) {
    ii = &instInfos[instIndex.lookup(inst.getOperation())];
    // Clock-only ports cannot change an eval result; like the cache path,
    // keep them bound on every pass instead of polling them.
    auto inst2 = ii->op;
    for (unsigned i = 0; i < inst2.getNumOperands(); ++i)
      if (i < ii->clockOnlyIn.size() && ii->clockOnlyIn[i])
        os << indent << ii->member << "->" << ii->inPorts[i] << " = "
           << nt.get(inst2.getOperand(i)) << ";\n";
  }

  std::string instName;
  llvm::SmallVector<Value> outputs;
  bool isMem = false;
  if (auto fifo = dyn_cast<pyc::FifoOp>(op)) {
    instName = nt.get(fifo.getInReady()) + "_inst";
    outputs = {fifo.getInReady(), fifo.getOutValid(), fifo.getOutData()};
  } else if (auto fifo = dyn_cast<pyc::AsyncFifoOp>(op)) {
    instName = nt.get(fifo.getInReady()) + "_inst";
    outputs = {fifo.getInReady(), fifo.getOutValid(), fifo.getOutData()};
  } else if (auto mem = dyn_cast<pyc::AsyncMemNMOp>(op)) {
    instName = asyncMemNMInstName.lookup(mem.getOperation());
    outputs.assign(mem.getRdatas().begin(), mem.getRdatas().end());
    isMem = true;
  }
  const std::string prefix = "_pyc_prim_" + std::to_string(k) + "_out_before";

  auto emitBody = [&](llvm::StringRef body) {
    if (ii) {
      emitInstanceEvalWithCache(*ii, body, llvm::StringRef());
      return;
    }
    emitPrimitiveOutputSnapshots(outputs, body, prefix);
    os << body << instName << (isMem ? "->eval();\n" : ".eval();\n");
    emitPrimitiveOutputWake(outputs, body, prefix);
  };

  if (allPlain) {
    // One OR-reduction condition speculatively checks the dirty bit and
    // every boundary snapshot; only a change updates snapshots and enters
    // the body.
    os << indent << "{\n";
    os << indent << "  const std::uint64_t _pyc_prim_guard = (_pyc_comb_dirty.word("
       << word << "u) & 0x" << llvm::utohexstr(bit) << "ull)";
    for (auto [i, input] : boundary)
      os << " | (" << snap(i) << " != " << nt.get(input) << ")";
    os << ";\n";
    os << indent << "  if (_pyc_prim_guard != 0) {\n";
    os << indent << "    _pyc_comb_dirty.take(" << k << "u);\n";
    for (auto [i, input] : boundary)
      os << indent << "    " << snap(i) << " = " << nt.get(input) << ";\n";
    emitBody(indent.str() + "    ");
    os << indent << "  }\n";
    os << indent << "}\n";
    return;
  }
  os << indent << "{\n";
  os << indent << "  bool _pyc_prim_inputs_changed = _pyc_comb_dirty.take(" << k
     << "u);\n";
  for (auto [i, input] : boundary) {
    if (isPlainEmittedName(nt.get(input))) {
      os << indent << "  _pyc_prim_inputs_changed |= (" << snap(i) << " != "
         << nt.get(input) << ");\n";
      os << indent << "  " << snap(i) << " = " << nt.get(input) << ";\n";
      continue;
    }
    os << indent << "  if (" << snap(i) << " != " << nt.get(input) << ") {\n";
    os << indent << "    " << snap(i) << " = " << nt.get(input) << ";\n";
    os << indent << "    _pyc_prim_inputs_changed = true;\n";
    os << indent << "  }\n";
  }
  os << indent << "  if (_pyc_prim_inputs_changed) {\n";
  emitBody(indent.str() + "    ");
  os << indent << "  }\n";
  os << indent << "}\n";
}

LogicalResult CppFuncEmitter::emitInstanceHelpers() {
  instanceEvalHelperNames.reserve(instInfos.size());
  for (unsigned idx = 0; idx < instInfos.size(); ++idx) {
    std::string helperName = "eval_instance_cached_" + std::to_string(idx);
    instanceEvalHelperNames.push_back(helperName);
  }

  auto emitInstanceEvalHelperDefinition = [&](const InstInfo &ii, llvm::StringRef helperName) {
    auto inst = ii.op;
    bool usePackedCache = usePackedInstanceEvalCache(ii);
    os << "  inline bool " << helperName << "(";
    if (parallelInstances)
      os << "std::uint64_t *_pyc_wake";
    os << ") {\n";
    os << "    bool _pyc_inst_changed = false;\n";
    os << "    #ifdef PYC_DISABLE_INSTANCE_EVAL_CACHE\n";
    for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
      std::string inValue = nt.get(inst.getOperand(i));
      os << "    " << ii.member << "->" << ii.inPorts[i] << " = " << inValue << ";\n";
    }
    os << "    " << ii.member << "->eval();\n";
    os << "    _pyc_inst_changed = true;\n";
    os << "    #else\n";
    std::string changedFlag = ii.member + "_eval_cache_changed";
    os << "    bool " << changedFlag << " = !" << ii.member << "_eval_cache_valid;\n";
    auto clockOnlyIn = [&](unsigned i) {
      return i < ii.clockOnlyIn.size() && ii.clockOnlyIn[i];
    };
    auto emitClockOnlyAssigns = [&](llvm::StringRef indent) {
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        if (!clockOnlyIn(i))
          continue;
        os << indent << ii.member << "->" << ii.inPorts[i] << " = "
           << nt.get(inst.getOperand(i)) << ";\n";
      }
    };
    if (usePackedCache) {
      os << "    std::array<std::uint64_t, " << instancePackedCacheWordCount(ii) << "> _pyc_inputs{};\n";
      os << "    std::size_t _pyc_inputs_off = 0;\n";
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        if (clockOnlyIn(i))
          continue;
        std::string inValue = nt.get(inst.getOperand(i));
        os << "    pyc::cpp::appendPackedWireWords(_pyc_inputs, _pyc_inputs_off, " << inValue << ");\n";
      }
      os << "    if (!" << changedFlag << " && (" << ii.member << "_eval_cache_words != _pyc_inputs)) " << changedFlag
         << " = true;\n";
      os << "    if (" << changedFlag << ") {\n";
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        std::string inValue = nt.get(inst.getOperand(i));
        os << "      " << ii.member << "->" << ii.inPorts[i] << " = " << inValue << ";\n";
      }
      os << "      " << ii.member << "->eval();\n";
      os << "      " << ii.member << "_eval_cache_words = _pyc_inputs;\n";
      os << "    } else {\n";
      emitClockOnlyAssigns("      ");
      os << "    }\n";
      os << "    _pyc_inst_changed = " << changedFlag << ";\n";
      os << "    " << ii.member << "_eval_cache_valid = true;\n";
      os << "    #endif\n";
    } else {
      os << "    #ifndef PYC_DISABLE_VERSIONED_INPUT_CACHE\n";
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        if (clockOnlyIn(i))
          continue;
        std::string cacheName = ii.member + "_eval_cache_in_" + std::to_string(i);
        std::string inValue = nt.get(inst.getOperand(i));
        std::string verName = ii.member + "_eval_cache_in_ver_" + std::to_string(i);
        std::string seenName = ii.member + "_eval_cache_in_seen_ver_" + std::to_string(i);
        unsigned inW = bitWidth(inst.getOperand(i).getType());
        os << "    if (" << ii.member << "_eval_cache_valid) {\n";
        if (inW <= 64) {
          std::string fpName = ii.member + "_eval_cache_in_fp_" + std::to_string(i);
          os << "      std::uint64_t _pyc_fp_" << i << " = static_cast<std::uint64_t>(" << inValue << ".value());\n";
          os << "      if (" << fpName << " != _pyc_fp_" << i << ") {\n";
          os << "        " << fpName << " = _pyc_fp_" << i << ";\n";
          os << "        " << cacheName << " = " << inValue << ";\n";
          os << "        ++" << verName << ";\n";
          os << "      }\n";
        } else {
          os << "      if (" << cacheName << " != " << inValue << ") {\n";
          os << "        " << cacheName << " = " << inValue << ";\n";
          os << "        ++" << verName << ";\n";
          os << "      }\n";
        }
        os << "    } else {\n";
        os << "      " << cacheName << " = " << inValue << ";\n";
        if (inW <= 64) {
          std::string fpName = ii.member + "_eval_cache_in_fp_" + std::to_string(i);
          os << "      " << fpName << " = static_cast<std::uint64_t>(" << inValue << ".value());\n";
        }
        os << "      ++" << verName << ";\n";
        os << "    }\n";
        os << "    if (!" << changedFlag << " && (" << seenName << " != " << verName << ")) " << changedFlag
           << " = true;\n";
        os << "    " << seenName << " = " << verName << ";\n";
      }
      os << "    if (" << changedFlag << ") {\n";
      emitClockOnlyAssigns("      ");
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        if (clockOnlyIn(i))
          continue;
        std::string cacheName = ii.member + "_eval_cache_in_" + std::to_string(i);
        os << "      " << ii.member << "->" << ii.inPorts[i] << " = " << cacheName << ";\n";
      }
      os << "      " << ii.member << "->eval();\n";
      os << "    } else {\n";
      emitClockOnlyAssigns("      ");
      os << "    }\n";
      os << "    #else\n";
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        if (clockOnlyIn(i))
          continue;
        std::string cacheName = ii.member + "_eval_cache_in_" + std::to_string(i);
        std::string inValue = nt.get(inst.getOperand(i));
        os << "    if (!" << changedFlag << " && (" << cacheName << " != " << inValue << ")) " << changedFlag
           << " = true;\n";
      }
      os << "    if (" << changedFlag << ") {\n";
      for (unsigned i = 0; i < inst.getNumOperands(); ++i) {
        if (clockOnlyIn(i))
          continue;
        std::string cacheName = ii.member + "_eval_cache_in_" + std::to_string(i);
        std::string inValue = nt.get(inst.getOperand(i));
        os << "      " << ii.member << "->" << ii.inPorts[i] << " = " << inValue << ";\n";
        os << "      " << cacheName << " = " << inValue << ";\n";
      }
      emitClockOnlyAssigns("      ");
      os << "      " << ii.member << "->eval();\n";
      os << "    } else {\n";
      emitClockOnlyAssigns("      ");
      os << "    }\n";
      os << "    #endif\n";
      os << "    _pyc_inst_changed = " << changedFlag << ";\n";
      os << "    " << ii.member << "_eval_cache_valid = true;\n";
      os << "    #endif\n";
    }
    // The current IR does not carry a callee output-to-input dependency
    // summary. Keep the conservative child input cache/eval, then publish each
    // output independently and wake only its local direct-comb users.
    os << "    bool _pyc_inst_output_changed = false;\n";
    for (unsigned i = 0; i < inst.getNumResults(); ++i) {
      Value result = inst.getResult(i);
      std::string resultName = nt.get(result);
      std::string childOutput = ii.member + "->" + ii.outPorts[i];
      if (isPlainEmittedName(resultName)) {
        os << "    {\n";
        os << "      const std::uint64_t _pyc_inst_ch = 0 - "
              "static_cast<std::uint64_t>("
           << resultName << " != " << childOutput << ");\n";
        os << "      " << resultName << " = " << childOutput << ";\n";
        os << "      _pyc_inst_output_changed |= (_pyc_inst_ch != 0);\n";
        emitMetadataCombFanout(result, os, *schedule, combIndex, nt, "      ",
                               parallelInstances, "_pyc_inst_ch");
        os << "    }\n";
        continue;
      }
      os << "    if (" << resultName << " != " << childOutput << ") {\n";
      os << "      " << resultName << " = " << childOutput << ";\n";
      os << "      _pyc_inst_output_changed = true;\n";
      emitMetadataCombFanout(result, os, *schedule, combIndex, nt, "      ",
                             parallelInstances);
      os << "    }\n";
    }
    // The fixed-point fallback converges on semantic output changes.
    os << "    _pyc_inst_changed = _pyc_inst_output_changed;\n";
    os << "    return _pyc_inst_changed;\n";
    os << "  }\n\n";
  };

  for (unsigned idx = 0; idx < instInfos.size(); ++idx)
    emitInstanceEvalHelperDefinition(instInfos[idx], instanceEvalHelperNames[idx]);
  return success();
}

} // namespace cpp_emit
} // namespace pyc
