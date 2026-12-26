/**
 * @file AsmCfgLiveness.hpp
 * @brief Basic-block CFG builder and backward iterative register-alias + condition-flag
 *        liveness analyzer for Assembly routines and arbitrary line ranges.
 */

#pragma once

#include "AsmIsaTables.hpp"
#include "AsmParser.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gridlock::core::refactor::asm_engine {

/** @brief Single basic block within a parsed assembly routine. */
struct AsmBasicBlock {
  std::size_t id = 0;
  std::size_t stmtBegin = 0;
  std::size_t stmtEnd = 0;
  std::uint32_t startLine = 0;
  std::uint32_t endLine = 0;
  std::string entryLabel;

  std::vector<std::size_t> succs;
  std::vector<std::size_t> preds;
  std::vector<std::string> externalTargets;

  bool hasIndirectJump = false;
  bool hasOpaqueRegion = false;
  bool isReturnBlock = false;
  bool hasCall = false;

  RegBitSet useRegs;
  RegBitSet defRegs;
  RegBitSet liveInRegs;
  RegBitSet liveOutRegs;

  bool flagsUse = false;
  bool flagsDef = false;
  bool flagsLiveIn = false;
  bool flagsLiveOut = false;
};

/** @brief Control-flow graph and converged register/flag liveness for one routine. */
struct AsmRoutineCfg {
  std::size_t routineIndex = 0;
  std::vector<AsmBasicBlock> blocks;
  std::vector<std::size_t> stmtToBlock;  ///< Indexed by `(stmtIndex - routine.stmtBegin)`.
  RegBitSet clobberedRegs;
  RegBitSet fixedRegTouches;
  bool hasIndirectControlFlow = false;
  bool hasOpaqueRegion = false;
  bool hasUnknownOpcode = false;
  bool hasCall = false;
  std::uint32_t iterationsRun = 0;
  bool converged = true;
};

/** @brief Per-statement exact liveness snapshot inside a routine. */
struct AsmStmtLiveness {
  RegBitSet liveBefore;
  RegBitSet liveAfter;
  bool flagsLiveBefore = false;
  bool flagsLiveAfter = false;
  InstrEffect effect;
};

/** @brief Exact liveness, control-flow, and ABI risk summary across `[startLine, endLine]`. */
struct AsmRangeLiveness {
  RegBitSet liveInRegs;
  RegBitSet liveOutRegs;
  RegBitSet clobberedRegs;
  RegBitSet fixedRegs;
  bool flagsLiveIn = false;
  bool flagsLiveOut = false;
  bool flagsClobbered = false;
  std::vector<std::string> internalLabels;
  std::vector<std::string> externalBranchTargets;
  std::vector<std::string> numericLabelRefs;
  bool hasMultipleExits = false;
  bool hasReturn = false;
  bool hasCall = false;
  bool hasOpaqueRegion = false;
  bool hasIndirectControlFlow = false;
  bool hasUnknownOpcode = false;
  bool usesStackRelative = false;
  bool modifiesStackPointer = false;
  bool touchesLinkRegister = false;
  bool touchesPlatformRegister = false;
};

/** @brief Builds a basic-block CFG and runs bounded backward dataflow for routine @p routineIndex. */
[[nodiscard]] AsmRoutineCfg buildRoutineCfg(const AsmProgram& prog, std::size_t routineIndex);

/** @brief Computes exact before/after liveness for every statement in @p cfg. */
[[nodiscard]] std::vector<AsmStmtLiveness> computePerStmtLiveness(const AsmProgram& prog,
                                                                  const AsmRoutineCfg& cfg);

/** @brief Analyzes register/flag liveness, branch exits, and ABI hazards in `[startLine, endLine]`. */
[[nodiscard]] AsmRangeLiveness analyzeRange(const AsmProgram& prog,
                                            const AsmRoutineCfg& cfg,
                                            std::uint32_t startLine,
                                            std::uint32_t endLine);

}  // namespace gridlock::core::refactor::asm_engine
