/**
 * @file DisassemblyCfgBuilder.hpp
 * @brief Stateless disassembly line normalization, branch target decoding, and basic-block CFG builder.
 */

#pragma once

#include "DisassemblyView.hpp"
#include "../../../core/binary/CapstoneDecoder.hpp"

#include <QString>
#include <QVector>
#include <cstdint>
#include <map>

namespace gridlock::ui {

/**
 * @struct DisassemblyCfgBuildResult
 * @brief Pure parsed CFG basic blocks, branch flow arcs, xrefs, address maps, and inferred function signature.
 */
struct DisassemblyCfgBuildResult {
  QVector<BranchArc> branchArcs;
  QVector<DisasmBasicBlock> basicBlocks;
  std::map<uint64_t, int> addrToLine;
  std::map<int, uint64_t> lineToAddr;
  QVector<XrefRecord> xrefs;
  QString activeSymbol;
  QString functionSignature;
  uint64_t entryAddress = 0ULL;
  bool hasInstructions = false;
};

/** @brief Finds the matching `>` for an outer `<...>` template symbol while skipping C++ operator tokens and `->`. */
int findClosingDisasmSymbolAngle(const QString& s, int openIdx);

/** @brief Middle-elides long strings while keeping two-thirds prefix context and trailing template/signature characters. */
QString elideMiddleDisasmText(const QString& text, int maxLen);

/** @brief Normalizes a raw GDB/objdump disassembly line, cleanly separating template symbols and mnemonics. */
QString normalizeDisassemblyLineText(const QString& rawLine);

/** @brief Extracts address, symbol name, mnemonic, and operands using balanced template scanning. */
bool splitDisassemblyLineText(const QString& line,
                              uint64_t* outAddr,
                              QString* outSymbol,
                              QString* outMnemonic,
                              QString* outOperands);

/** @brief Compactly elides long demangled template lines for CFG block rendering while keeping address/mnemonic clear. */
QString formatCfgBlockDisplayLine(const QString& rawLine);

/** @brief Parses raw disassembly text into basic blocks, branch flow arcs, xrefs, and reconstructed signature. */
DisassemblyCfgBuildResult buildDisassemblyCfg(const QString& asmCode,
                                              const QString& currentActiveSymbol = QString());

/** @brief Builds CFG basic blocks, branch arcs, and xrefs directly from structured DecodedInstruction metadata. */
DisassemblyCfgBuildResult buildDisassemblyCfg(
    const QVector<gridlock::core::DecodedInstruction>& decodedInstructions,
    const QString& currentActiveSymbol = QString(),
    const QStringList& formattedLines = {});

}  // namespace gridlock::ui
