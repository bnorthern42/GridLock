/**
 * @file AsmCfgLiveness.cpp
 * @brief Basic-block CFG construction and bounded backward iterative register-alias and
 *        condition-flag liveness analysis for NASM, GAS x86-64, AArch64, and ARM32.
 */

#include "AsmCfgLiveness.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::asm_engine {

namespace {

constexpr std::uint32_t kMaxDataflowIterations = 256u;

[[nodiscard]] bool isTerminatorEffect(const InstrEffect& e) noexcept {
  return e.isReturn || e.isUncondBranch || e.isCondBranch || e.isIndirectBranch;
}

void pushUnique(std::vector<std::size_t>& vec, std::size_t val) {
  if (std::find(vec.begin(), vec.end(), val) == vec.end()) vec.push_back(val);
}

void pushUniqueStr(std::vector<std::string>& vec, const std::string& val) {
  if (std::find(vec.begin(), vec.end(), val) == vec.end()) vec.push_back(val);
}

[[nodiscard]] std::optional<std::size_t> resolveNumericTargetStmt(
    const AsmProgram& prog,
    std::size_t routineBegin,
    std::size_t routineEnd,
    std::size_t fromStmt,
    int numericId,
    bool forward) noexcept {
  if (forward) {
    for (std::size_t si = fromStmt + 1; si < routineEnd; ++si) {
      if (prog.statements[si].kind == AsmStatementKind::Label) {
        const AsmLabelDef& lbl = prog.labels[prog.statements[si].detailIndex];
        if (lbl.kind == AsmLabelKind::GasNumeric && lbl.numericId == numericId) return si;
      }
    }
  } else {
    for (std::size_t si = fromStmt; si > routineBegin; --si) {
      const std::size_t idx = si - 1;
      if (prog.statements[idx].kind == AsmStatementKind::Label) {
        const AsmLabelDef& lbl = prog.labels[prog.statements[idx].detailIndex];
        if (lbl.kind == AsmLabelKind::GasNumeric && lbl.numericId == numericId) return idx;
      }
    }
  }
  return std::nullopt;
}

}  // namespace

AsmRoutineCfg buildRoutineCfg(const AsmProgram& prog, std::size_t routineIndex) {
  AsmRoutineCfg cfg;
  cfg.routineIndex = routineIndex;
  if (routineIndex >= prog.routines.size()) return cfg;

  const AsmRoutine& r = prog.routines[routineIndex];
  if (r.stmtBegin >= r.stmtEnd || r.stmtEnd > prog.statements.size()) return cfg;

  const std::size_t count = r.stmtEnd - r.stmtBegin;
  std::vector<bool> isLeader(count, false);
  isLeader[0] = true;

  std::vector<InstrEffect> effects(count);
  for (std::size_t off = 0; off < count; ++off) {
    const AsmStatement& st = prog.statements[r.stmtBegin + off];
    if (st.isOpaque) cfg.hasOpaqueRegion = true;
    if (st.kind == AsmStatementKind::Label && off > 0) {
      isLeader[off] = true;
    } else if (st.kind == AsmStatementKind::Instruction) {
      const AsmInstruction& ins = prog.instructions[st.detailIndex];
      effects[off] = analyzeInstructionEffect(ins, prog.dialect);
      const InstrEffect& eff = effects[off];
      cfg.clobberedRegs = cfg.clobberedRegs | eff.writeRegs;
      cfg.fixedRegTouches = cfg.fixedRegTouches | eff.fixedRegs;
      if (eff.isCall) cfg.hasCall = true;
      if (eff.isIndirectBranch) cfg.hasIndirectControlFlow = true;
      if (eff.isUnknownOpcode) cfg.hasUnknownOpcode = true;
      if (isTerminatorEffect(eff) && off + 1 < count) {
        isLeader[off + 1] = true;
      }
    }
  }

  // Partition into basic blocks.
  cfg.stmtToBlock.assign(count, 0);
  std::unordered_map<std::string, std::size_t> labelToBlock;

  for (std::size_t off = 0; off < count;) {
    std::size_t endOff = off + 1;
    while (endOff < count && !isLeader[endOff]) ++endOff;

    AsmBasicBlock bb;
    bb.id = cfg.blocks.size();
    bb.stmtBegin = r.stmtBegin + off;
    bb.stmtEnd = r.stmtBegin + endOff;
    bb.startLine = prog.statements[bb.stmtBegin].lineIndex;
    bb.endLine = prog.statements[bb.stmtEnd - 1].lineIndex;

    for (std::size_t k = off; k < endOff; ++k) {
      cfg.stmtToBlock[k] = bb.id;
      const AsmStatement& st = prog.statements[r.stmtBegin + k];
      if (st.isOpaque) bb.hasOpaqueRegion = true;
      if (st.kind == AsmStatementKind::Label) {
        const AsmLabelDef& lbl = prog.labels[st.detailIndex];
        if (bb.entryLabel.empty()) bb.entryLabel = lbl.name;
        if (lbl.kind != AsmLabelKind::GasNumeric) {
          labelToBlock[lbl.name] = bb.id;
          if (!lbl.fullQualifiedName.empty()) labelToBlock[lbl.fullQualifiedName] = bb.id;
        }
      } else if (st.kind == AsmStatementKind::Instruction) {
        const InstrEffect& eff = effects[k];
        // Block-level USE/DEF accumulation (use before any def in block).
        const RegBitSet newUses = eff.readRegs.subtract(bb.defRegs);
        bb.useRegs = bb.useRegs | newUses;
        bb.defRegs = bb.defRegs | eff.writeRegs;

        const bool readsF =
            (eff.flagEffects & (FlagEffectBits::ReadsFlags | FlagEffectBits::MayReadWriteFlags)) != 0u;
        const bool writesF =
            (eff.flagEffects & (FlagEffectBits::WritesFlags | FlagEffectBits::MayReadWriteFlags)) != 0u;
        if (readsF && !bb.flagsDef) bb.flagsUse = true;
        if (writesF) bb.flagsDef = true;

        if (eff.isCall) bb.hasCall = true;
        if (eff.isReturn) bb.isReturnBlock = true;
        if (eff.isIndirectBranch) bb.hasIndirectJump = true;
      }
    }

    cfg.blocks.push_back(std::move(bb));
    off = endOff;
  }

  // Wire successor / predecessor edges.
  for (std::size_t bi = 0; bi < cfg.blocks.size(); ++bi) {
    AsmBasicBlock& bb = cfg.blocks[bi];
    bool fallsThrough = true;
    for (std::size_t si = bb.stmtBegin; si < bb.stmtEnd; ++si) {
      const AsmStatement& st = prog.statements[si];
      if (st.kind != AsmStatementKind::Instruction) continue;
      const InstrEffect& eff = effects[si - r.stmtBegin];
      if (eff.isReturn) {
        fallsThrough = false;
      } else if (eff.isUncondBranch || eff.isCondBranch) {
        if (eff.isUncondBranch) fallsThrough = false;
        if (eff.hasNumericBranchTarget) {
          const auto targetStmt = resolveNumericTargetStmt(
              prog, r.stmtBegin, r.stmtEnd, si, eff.numericTargetId, eff.numericTargetForward);
          if (targetStmt.has_value()) {
            const std::size_t dstBlk = cfg.stmtToBlock[*targetStmt - r.stmtBegin];
            pushUnique(bb.succs, dstBlk);
          } else {
            bb.externalTargets.push_back(
                std::to_string(eff.numericTargetId) + (eff.numericTargetForward ? "f" : "b"));
          }
        } else if (!eff.directBranchTarget.empty()) {
          if (const auto it = labelToBlock.find(eff.directBranchTarget); it != labelToBlock.end()) {
            pushUnique(bb.succs, it->second);
          } else {
            bb.externalTargets.push_back(eff.directBranchTarget);
          }
        }
      }
    }
    if (fallsThrough && bi + 1 < cfg.blocks.size()) {
      pushUnique(bb.succs, bi + 1);
    }
  }
  for (std::size_t bi = 0; bi < cfg.blocks.size(); ++bi) {
    for (std::size_t succ : cfg.blocks[bi].succs) {
      if (succ < cfg.blocks.size()) pushUnique(cfg.blocks[succ].preds, bi);
    }
  }

  // Backward iterative liveness dataflow (canonical regs + condition flags).
  const AsmAbiProfile abi = abiProfileFor(prog.dialect);
  RegBitSet exitLiveSeed = abi.returnRegs | abi.calleeSaved;
  if (abi.stackPointer != kInvalidReg) exitLiveSeed.set(abi.stackPointer);

  bool changed = true;
  std::uint32_t iter = 0;
  while (changed && iter < kMaxDataflowIterations) {
    changed = false;
    ++iter;
    for (std::size_t idx = cfg.blocks.size(); idx > 0; --idx) {
      AsmBasicBlock& bb = cfg.blocks[idx - 1];
      RegBitSet outR;
      bool outF = false;
      if (bb.isReturnBlock || !bb.externalTargets.empty() || bb.hasIndirectJump) {
        outR = exitLiveSeed;
      }
      for (std::size_t s : bb.succs) {
        outR = outR | cfg.blocks[s].liveInRegs;
        outF = outF || cfg.blocks[s].flagsLiveIn;
      }
      const RegBitSet inR = bb.useRegs | outR.subtract(bb.defRegs);
      const bool inF = bb.flagsUse || (outF && !bb.flagsDef);

      if (!(outR == bb.liveOutRegs) || !(inR == bb.liveInRegs) ||
          outF != bb.flagsLiveOut || inF != bb.flagsLiveIn) {
        bb.liveOutRegs = outR;
        bb.liveInRegs = inR;
        bb.flagsLiveOut = outF;
        bb.flagsLiveIn = inF;
        changed = true;
      }
    }
  }
  cfg.iterationsRun = iter;
  cfg.converged = !changed;
  return cfg;
}

std::vector<AsmStmtLiveness> computePerStmtLiveness(const AsmProgram& prog,
                                                    const AsmRoutineCfg& cfg) {
  std::vector<AsmStmtLiveness> out;
  if (cfg.routineIndex >= prog.routines.size()) return out;
  const AsmRoutine& r = prog.routines[cfg.routineIndex];
  if (r.stmtBegin >= r.stmtEnd) return out;

  out.resize(r.stmtEnd - r.stmtBegin);
  for (const AsmBasicBlock& bb : cfg.blocks) {
    RegBitSet curRegs = bb.liveOutRegs;
    bool curFlags = bb.flagsLiveOut;
    for (std::size_t si = bb.stmtEnd; si > bb.stmtBegin; --si) {
      const std::size_t stmtIdx = si - 1;
      const std::size_t off = stmtIdx - r.stmtBegin;
      AsmStmtLiveness& sl = out[off];
      sl.liveAfter = curRegs;
      sl.flagsLiveAfter = curFlags;

      const AsmStatement& st = prog.statements[stmtIdx];
      if (st.kind == AsmStatementKind::Instruction) {
        sl.effect = analyzeInstructionEffect(prog.instructions[st.detailIndex], prog.dialect);
        curRegs = sl.effect.readRegs | curRegs.subtract(sl.effect.writeRegs);
        const bool readsF =
            (sl.effect.flagEffects & (FlagEffectBits::ReadsFlags | FlagEffectBits::MayReadWriteFlags)) != 0u;
        const bool writesF =
            (sl.effect.flagEffects & (FlagEffectBits::WritesFlags | FlagEffectBits::MayReadWriteFlags)) != 0u;
        curFlags = readsF || (curFlags && !writesF);
      }
      sl.liveBefore = curRegs;
      sl.flagsLiveBefore = curFlags;
    }
  }
  return out;
}

AsmRangeLiveness analyzeRange(const AsmProgram& prog,
                              const AsmRoutineCfg& cfg,
                              std::uint32_t startLine,
                              std::uint32_t endLine) {
  AsmRangeLiveness res;
  if (cfg.routineIndex >= prog.routines.size() || startLine > endLine) return res;
  const AsmRoutine& r = prog.routines[cfg.routineIndex];
  const AsmAbiProfile abi = abiProfileFor(prog.dialect);
  const std::vector<AsmStmtLiveness> perStmt = computePerStmtLiveness(prog, cfg);

  res.hasOpaqueRegion = prog.hasOpaqueInLines(startLine, endLine);

  std::unordered_set<std::string> internalSet;
  bool sawFirst = false;
  std::size_t firstOff = 0;
  std::size_t lastOff = 0;

  for (std::size_t si = r.stmtBegin; si < r.stmtEnd; ++si) {
    const AsmStatement& st = prog.statements[si];
    if (st.lineIndex < startLine || st.lineIndex > endLine) continue;
    const std::size_t off = si - r.stmtBegin;
    if (!sawFirst) {
      firstOff = off;
      sawFirst = true;
    }
    lastOff = off;
    if (st.isOpaque) res.hasOpaqueRegion = true;

    if (st.kind == AsmStatementKind::Label) {
      const AsmLabelDef& lbl = prog.labels[st.detailIndex];
      internalSet.insert(lbl.name);
      if (!lbl.fullQualifiedName.empty()) internalSet.insert(lbl.fullQualifiedName);
      pushUniqueStr(res.internalLabels, lbl.name);
    }
  }
  if (!sawFirst) return res;

  res.liveInRegs = perStmt[firstOff].liveBefore;
  res.flagsLiveIn = perStmt[firstOff].flagsLiveBefore;
  res.liveOutRegs = perStmt[lastOff].liveAfter;
  res.flagsLiveOut = perStmt[lastOff].flagsLiveAfter;

  for (std::size_t off = firstOff; off <= lastOff; ++off) {
    const AsmStatement& st = prog.statements[r.stmtBegin + off];
    if (st.lineIndex < startLine || st.lineIndex > endLine) continue;
    if (st.kind != AsmStatementKind::Instruction) continue;

    const InstrEffect& eff = perStmt[off].effect;
    res.clobberedRegs = res.clobberedRegs | eff.writeRegs;
    res.fixedRegs = res.fixedRegs | eff.fixedRegs;
    if ((eff.flagEffects & (FlagEffectBits::WritesFlags | FlagEffectBits::MayReadWriteFlags)) != 0u) {
      res.flagsClobbered = true;
    }
    if (eff.isReturn) res.hasReturn = true;
    if (eff.isCall) res.hasCall = true;
    if (eff.isIndirectBranch) res.hasIndirectControlFlow = true;
    if (eff.isUnknownOpcode) res.hasUnknownOpcode = true;
    if (eff.usesStackRelativeMem) res.usesStackRelative = true;
    if (abi.stackPointer != kInvalidReg && eff.writeRegs.test(abi.stackPointer)) {
      res.modifiesStackPointer = true;
    }
    if (eff.touchesLinkRegister ||
        (abi.linkRegister != kInvalidReg &&
         (eff.readRegs.test(abi.linkRegister) || eff.writeRegs.test(abi.linkRegister)))) {
      res.touchesLinkRegister = true;
    }
    if ((eff.readRegs & abi.platformReserved).any() || (eff.writeRegs & abi.platformReserved).any()) {
      res.touchesPlatformRegister = true;
    }

    if (eff.isUncondBranch || eff.isCondBranch) {
      if (eff.hasNumericBranchTarget) {
        const std::string tag =
            std::to_string(eff.numericTargetId) + (eff.numericTargetForward ? "f" : "b");
        pushUniqueStr(res.numericLabelRefs, tag);
        const auto tgt = resolveNumericTargetStmt(
            prog, r.stmtBegin, r.stmtEnd, r.stmtBegin + off, eff.numericTargetId, eff.numericTargetForward);
        if (!tgt.has_value() || prog.statements[*tgt].lineIndex < startLine ||
            prog.statements[*tgt].lineIndex > endLine) {
          pushUniqueStr(res.externalBranchTargets, tag);
        }
      } else if (!eff.directBranchTarget.empty() && !internalSet.contains(eff.directBranchTarget)) {
        pushUniqueStr(res.externalBranchTargets, eff.directBranchTarget);
      }
    }
  }

  const std::size_t exitCount =
      res.externalBranchTargets.size() + (res.hasReturn ? 1u : 0u);
  res.hasMultipleExits = (exitCount > 1u) || (exitCount >= 1u && !perStmt[lastOff].effect.isUncondBranch &&
                                              !perStmt[lastOff].effect.isReturn);
  return res;
}

}  // namespace gridlock::core::refactor::asm_engine
