/**
 * @file DisassemblyCfgBuilder.cpp
 * @brief Stateless disassembly line normalization, branch target decoding, and basic-block CFG construction.
 */

#include "DisassemblyCfgBuilder.hpp"
#include <algorithm>

#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <utility>

namespace gridlock::ui {

int findClosingDisasmSymbolAngle(const QString& s, int openIdx) {
  int depth = 1;
  for (int i = openIdx + 1; i < s.size(); ++i) {
    // Skip overloaded operator tokens (<<, >>, <=, >=, <=>, ->*, ->, <, >) that unbalance depth.
    if (s.mid(i).startsWith(QLatin1String("operator")) &&
        (i == openIdx + 1 || (!s[i - 1].isLetterOrNumber() && s[i - 1] != QLatin1Char('_')))) {
      i += 8;
      while (i < s.size() && s[i] == QLatin1Char(' ')) {
        ++i;
      }
      for (const QLatin1String op :
           {QLatin1String("<<="), QLatin1String(">>="), QLatin1String("<=>"),
            QLatin1String("->*"), QLatin1String("<<"),  QLatin1String(">>"),
            QLatin1String("<="),  QLatin1String(">="),  QLatin1String("->"),
            QLatin1String("<"),   QLatin1String(">")}) {
        if (s.mid(i).startsWith(op)) {
          i += op.size() - 1;
          break;
        }
      }
      continue;
    }
    if (s[i] == QLatin1Char('>') && i > openIdx + 1 && s[i - 1] == QLatin1Char('-')) {
      continue;
    }
    if (s[i] == QLatin1Char('<')) {
      ++depth;
    } else if (s[i] == QLatin1Char('>') && --depth == 0) {
      return i;
    }
  }
  const int colonFallback = s.indexOf(QStringLiteral(">:"), openIdx + 1);
  return (colonFallback > openIdx) ? colonFallback : s.lastIndexOf(QLatin1Char('>'));
}

QString elideMiddleDisasmText(const QString& text, int maxLen) {
  if (text.size() <= maxLen || maxLen <= 5) {
    return text.left(std::max<qsizetype>(text.size(), 0) <= maxLen ? text.size() : maxLen);
  }
  const int keepLeft = ((maxLen - 3) * 2) / 3;
  const int keepRight = (maxLen - 3) - keepLeft;
  return text.left(keepLeft) + QStringLiteral("...") + text.right(keepRight);
}

QString normalizeDisassemblyLineText(const QString& rawLine) {
  static const QRegularExpression leadAddrRe(
      QStringLiteral("^\\s*(=>\\s*)?(0x[0-9a-fA-F]+)\\s*(.*)$"));
  static const QRegularExpression hexOffRe(
      QStringLiteral("^(.+?)\\+0x([0-9a-fA-F]+)$"));
  static const QRegularExpression xMnemRe(
      QStringLiteral("^x(jmpq?|callq?|je|jz|jne|jnz|jg|jge|jl|jle|ja|jae|jb|jbe|js|jns|jo|jno)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression gluedRe(
      QStringLiteral("([)>])(callq?|jmpq?|je|jz|jne|jnz|jg|jge|jl|jle|ja|jae|jb|jbe|js|jns|jo|jno|pushq?|popq?|mov[a-z]*|lea[a-z]*|cmp[a-z]*|test[a-z]*|xor[a-z]*|add[a-z]*|sub[a-z]*|retq?)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression bareTargetRe(
      QStringLiteral("\\b(jmpq?|callq?|je|jz|jne|jnz|jg|jge|jl|jle|ja|jae|jb|jbe|js|jns|jo|jno|b(?:\\.[a-z]{2})?|bl|cbn?z|tbn?z)\\s+(?!0x)([0-9a-fA-F]{4,16})\\b"),
      QRegularExpression::CaseInsensitiveOption);
  const auto lm = leadAddrRe.match(rawLine.trimmed());
  if (!lm.hasMatch()) return rawLine;
  const QString arrow = lm.captured(1).trimmed().isEmpty() ? QString() : QStringLiteral("=> ");
  QString rest = lm.captured(3).trimmed();
  if (rest.startsWith(QLatin1Char('<'))) {
    const int closeIdx = findClosingDisasmSymbolAngle(rest, 0);
    if (closeIdx > 0) {
      QString symInner = rest.mid(1, closeIdx - 1).trimmed();
      const auto hm = hexOffRe.match(symInner);
      if (hm.hasMatch()) {
        bool ok = false;
        const uint64_t off = hm.captured(2).toULongLong(&ok, 16);
        if (ok) symInner = QStringLiteral("%1+%2").arg(hm.captured(1)).arg(off);
      }
      QString after = rest.mid(closeIdx + 1).trimmed();
      if (after.startsWith(QLatin1Char(':'))) after = after.mid(1).trimmed();
      after.replace(xMnemRe, QStringLiteral("\\1"));
      rest = QStringLiteral("<%1>: %2").arg(symInner, after);
    }
  }
  rest.replace(gluedRe, QStringLiteral("\\1: \\2"));
  rest.replace(bareTargetRe, QStringLiteral("\\1 0x\\2"));
  return arrow + lm.captured(2) + QLatin1Char(' ') + rest;
}

bool splitDisassemblyLineText(const QString& line,
                              uint64_t* outAddr,
                              QString* outSymbol,
                              QString* outMnemonic,
                              QString* outOperands) {
  static const QRegularExpression leadAddrRe(
      QStringLiteral("^\\s*(?:=>\\s*)?(0x[0-9a-fA-F]+)\\s*(.*)$"));
  static const QRegularExpression tailOffRe(
      QStringLiteral("^(.+?)(?:\\+(?:0x[0-9a-fA-F]+|\\d+))$"));
  static const QRegularExpression mnemRegex(
      QStringLiteral("^([a-zA-Z0-9_\\.]+)\\s*(.*)$"));
  const auto lm = leadAddrRe.match(line);
  if (!lm.hasMatch()) return false;
  bool ok = false;
  const uint64_t addr = lm.captured(1).toULongLong(&ok, 16);
  if (!ok) return false;
  if (outAddr) *outAddr = addr;
  QString rest = lm.captured(2).trimmed();
  QString sym;
  if (rest.startsWith(QLatin1Char('<'))) {
    const int closeIdx = findClosingDisasmSymbolAngle(rest, 0);
    if (closeIdx > 0) {
      sym = rest.mid(1, closeIdx - 1).trimmed();
      const auto om = tailOffRe.match(sym);
      if (om.hasMatch()) sym = om.captured(1).trimmed();
      rest = rest.mid(closeIdx + 1).trimmed();
      if (rest.startsWith(QLatin1Char(':'))) rest = rest.mid(1).trimmed();
    }
  } else if (rest.startsWith(QLatin1Char(':'))) {
    rest = rest.mid(1).trimmed();
  }
  if (outSymbol) *outSymbol = sym;
  const auto mm = mnemRegex.match(rest);
  if (outMnemonic) *outMnemonic = mm.hasMatch() ? mm.captured(1).toLower() : QString();
  if (outOperands) *outOperands = mm.hasMatch() ? mm.captured(2) : rest;
  return true;
}

QString formatCfgBlockDisplayLine(const QString& rawLine) {
  constexpr int kMaxCfgLineChars = 90;
  if (rawLine.size() <= kMaxCfgLineChars) return rawLine;
  if (rawLine.startsWith(QStringLiteral("(fcn)")) || rawLine.startsWith(QLatin1Char(';'))) {
    return elideMiddleDisasmText(rawLine, kMaxCfgLineChars);
  }
  static const QRegularExpression leadAddrRe(
      QStringLiteral("^\\s*(?:=>\\s*)?(0x[0-9a-fA-F]+)\\s*(.*)$"));
  static const QRegularExpression tailDecRe(
      QStringLiteral("^(.+?)(\\+\\d+)$"));
  const auto lm = leadAddrRe.match(rawLine);
  if (!lm.hasMatch()) return elideMiddleDisasmText(rawLine, kMaxCfgLineChars);
  const QString addrStr = lm.captured(1);
  QString rest = lm.captured(2).trimmed(), symPrefix;
  if (rest.startsWith(QLatin1Char('<'))) {
    const int closeIdx = findClosingDisasmSymbolAngle(rest, 0);
    if (closeIdx > 0) {
      QString tag = rest.mid(1, closeIdx - 1).trimmed();
      if (tag.size() > 26) {
        const auto tm = tailDecRe.match(tag);
        tag = tm.hasMatch()
                  ? (elideMiddleDisasmText(tm.captured(1), static_cast<int>(std::max<qsizetype>(8, 26 - tm.captured(2).size()))) + tm.captured(2))
                  : elideMiddleDisasmText(tag, 26);
      }
      symPrefix = QStringLiteral(" <%1>: ").arg(tag);
      rest = rest.mid(closeIdx + 1).trimmed();
      if (rest.startsWith(QLatin1Char(':'))) rest = rest.mid(1).trimmed();
    }
  } else {
    if (rest.startsWith(QLatin1Char(':'))) rest = rest.mid(1).trimmed();
    symPrefix = QStringLiteral(": ");
  }
  const int semiIdx = rest.indexOf(QLatin1Char(';'));
  QString codePart = (semiIdx >= 0) ? rest.left(semiIdx).trimmed() : rest;
  const QString commentPart = (semiIdx >= 0) ? rest.mid(semiIdx).trimmed() : QString();
  const int opAng = codePart.indexOf(QLatin1Char('<'));
  if (opAng >= 0 && codePart.size() > 48) {
    const int opClose = findClosingDisasmSymbolAngle(codePart, opAng);
    if (opClose > opAng + 28) {
      codePart = codePart.left(opAng + 1) +
                 elideMiddleDisasmText(codePart.mid(opAng + 1, opClose - opAng - 1), 26) +
                 codePart.mid(opClose);
    }
  }
  const int budget = static_cast<int>(std::max<qsizetype>(24, kMaxCfgLineChars - addrStr.size() - symPrefix.size()));
  QString body = commentPart.isEmpty() ? codePart : (codePart + QLatin1Char(' ') + commentPart);
  if (body.size() > budget) {
    body = (!commentPart.isEmpty() && commentPart.size() <= 14 && budget > commentPart.size() + 14)
               ? (elideMiddleDisasmText(codePart, budget - commentPart.size() - 1) + QLatin1Char(' ') + commentPart)
               : elideMiddleDisasmText(body, budget);
  }
  return addrStr + symPrefix + body;
}

namespace {

struct ParsedCfgInst {
  int lineIndex = -1;
  uint64_t address = 0;
  QString rawLine;
  QString mnemonic;
  uint64_t targetAddr = 0;
  bool isUnconditionalBranch = false;
  bool isConditionalBranch = false;
  bool isRet = false;
};

void finalizeCfgFromParsedInstructions(const QVector<ParsedCfgInst>& instructions,
                                       DisassemblyCfgBuildResult& out) {
  if (instructions.isEmpty()) return;

  out.hasInstructions = true;
  out.entryAddress = instructions.first().address;
  if (out.activeSymbol.isEmpty()) {
    out.activeSymbol = QStringLiteral("sub_%1").arg(out.entryAddress, 0, 16);
  }

  QSet<uint64_t> blockLeaders;
  blockLeaders.insert(instructions.first().address);

  for (int idx = 0; idx < instructions.size(); ++idx) {
    const ParsedCfgInst& inst = instructions[idx];
    if (inst.isConditionalBranch || inst.isUnconditionalBranch) {
      if (inst.targetAddr != 0) {
        if (const auto targetIt = out.addrToLine.find(inst.targetAddr); targetIt != out.addrToLine.end()) {
          out.branchArcs.append(BranchArc{inst.lineIndex,
                                          targetIt->second,
                                          inst.address,
                                          inst.targetAddr,
                                          inst.isConditionalBranch});
          blockLeaders.insert(inst.targetAddr);
        }
      }
      if (idx + 1 < instructions.size()) blockLeaders.insert(instructions[idx + 1].address);
    } else if (inst.isRet && idx + 1 < instructions.size()) {
      blockLeaders.insert(instructions[idx + 1].address);
    }
  }

  DisasmBasicBlock currentBlock;
  bool hasCurrent = false;

  for (int idx = 0; idx < instructions.size(); ++idx) {
    const ParsedCfgInst& inst = instructions[idx];
    if (blockLeaders.contains(inst.address)) {
      if (hasCurrent) out.basicBlocks.append(currentBlock);
      currentBlock = DisasmBasicBlock{};
      currentBlock.startAddress = inst.address;
      currentBlock.endAddress = inst.address;
      hasCurrent = true;
    }

    currentBlock.endAddress = inst.address;
    currentBlock.lines.append(inst.rawLine);

    const bool isNextLeader =
        (idx + 1 < instructions.size()) && blockLeaders.contains(instructions[idx + 1].address);
    const bool isLast = (idx + 1 == instructions.size());

    if (isNextLeader || isLast) {
      if (inst.isConditionalBranch) {
        if (inst.targetAddr != 0) {
          currentBlock.trueTarget = inst.targetAddr;
          currentBlock.successors.append(inst.targetAddr);
        }
        if (idx + 1 < instructions.size()) {
          currentBlock.falseTarget = instructions[idx + 1].address;
          if (!currentBlock.successors.contains(currentBlock.falseTarget)) {
            currentBlock.successors.append(currentBlock.falseTarget);
          }
        }
      } else if (inst.isUnconditionalBranch) {
        if (inst.targetAddr != 0) {
          currentBlock.trueTarget = inst.targetAddr;
          currentBlock.successors.append(inst.targetAddr);
        }
      } else if (!inst.isRet && idx + 1 < instructions.size()) {
        currentBlock.falseTarget = instructions[idx + 1].address;
        currentBlock.successors.append(currentBlock.falseTarget);
      }
    }
  }

  if (hasCurrent) out.basicBlocks.append(currentBlock);

  bool hasArgcArgv = false;
  for (const auto& inst : instructions) {
    if (inst.rawLine.contains(QStringLiteral("argc")) ||
        inst.rawLine.contains(QStringLiteral("MPI_Init")) ||
        inst.rawLine.contains(QStringLiteral("[rbp-0x88]"))) {
      hasArgcArgv = true;
      break;
    }
  }
  out.functionSignature = (hasArgcArgv || out.activeSymbol == QStringLiteral("sym.main"))
                              ? QStringLiteral("int %1(int argc, char **argv)").arg(out.activeSymbol)
                              : QStringLiteral("int %1(void)").arg(out.activeSymbol);
}

}  // namespace

DisassemblyCfgBuildResult buildDisassemblyCfg(const QString& asmCode,
                                              const QString& currentActiveSymbol) {
  DisassemblyCfgBuildResult out;
  out.activeSymbol = currentActiveSymbol;

  QVector<ParsedCfgInst> instructions;
  const QStringList lines = asmCode.split('\n');
  static const QRegularExpression targetHexRegex(QStringLiteral("(0x[0-9a-fA-F]+)"));
  static const QRegularExpression ripRegex(QStringLiteral("\\[rip\\s*([+-])\\s*(0x[0-9a-fA-F]+)\\]"));
  static const QSet<QString> uncondBranches = {
      QStringLiteral("jmp"),   QStringLiteral("jmpq"),  QStringLiteral("b"),
      QStringLiteral("br"),    QStringLiteral("braa"),  QStringLiteral("braaz"),
      QStringLiteral("brab"),  QStringLiteral("brabz")};
  static const QSet<QString> condBranches = {
      QStringLiteral("je"),   QStringLiteral("jz"),   QStringLiteral("jne"),  QStringLiteral("jnz"),
      QStringLiteral("jg"),   QStringLiteral("jge"),  QStringLiteral("jl"),   QStringLiteral("jle"),
      QStringLiteral("ja"),   QStringLiteral("jae"),  QStringLiteral("jb"),   QStringLiteral("jbe"),
      QStringLiteral("js"),   QStringLiteral("jns"),  QStringLiteral("jo"),   QStringLiteral("jno"),
      QStringLiteral("cbz"),  QStringLiteral("cbnz"), QStringLiteral("tbz"),  QStringLiteral("tbnz"),
      QStringLiteral("b.eq"), QStringLiteral("b.ne"), QStringLiteral("b.cs"), QStringLiteral("b.hs"),
      QStringLiteral("b.cc"), QStringLiteral("b.lo"), QStringLiteral("b.mi"), QStringLiteral("b.pl"),
      QStringLiteral("b.vs"), QStringLiteral("b.vc"), QStringLiteral("b.hi"), QStringLiteral("b.ls"),
      QStringLiteral("b.ge"), QStringLiteral("b.lt"), QStringLiteral("b.gt"), QStringLiteral("b.le")};
  static const QSet<QString> callMnemonics = {
      QStringLiteral("call"),  QStringLiteral("callq"), QStringLiteral("bl"),
      QStringLiteral("blr"),   QStringLiteral("blraa"), QStringLiteral("blraaz"),
      QStringLiteral("blrab"), QStringLiteral("blrabz")};
  static const QSet<QString> retMnemonics = {
      QStringLiteral("ret"), QStringLiteral("retq"), QStringLiteral("retaa"),
      QStringLiteral("retab"), QStringLiteral("eret")};
  auto extractLastHexTarget = [&](const QString& ops) -> uint64_t {
    uint64_t target = 0ULL;
    auto it = targetHexRegex.globalMatch(ops);
    while (it.hasNext()) {
      bool tok = false;
      const uint64_t parsed = it.next().captured(1).toULongLong(&tok, 16);
      if (tok) target = parsed;
    }
    return target;
  };

  struct PendingRipXref {
    int instIdx;
    uint64_t addr;
    bool isAdd;
    uint64_t offset;
    QString mnem;
    QString rawLine;
  };
  QVector<PendingRipXref> pendingRipXrefs;

  for (int i = 0; i < lines.size(); ++i) {
    const QString& line = lines[i];
    uint64_t addr = 0;
    QString symName, mnem, operands;
    if (!splitDisassemblyLineText(line, &addr, &symName, &mnem, &operands)) continue;
    if (!symName.isEmpty() && instructions.isEmpty()) {
      out.activeSymbol = QStringLiteral("sym.") + symName;
    }

    ParsedCfgInst inst;
    inst.lineIndex = i;
    inst.address = addr;
    inst.rawLine = line.trimmed();
    inst.mnemonic = mnem;
    if (uncondBranches.contains(mnem) || mnem == QStringLiteral("b.al") ||
        mnem == QStringLiteral("b.nv")) {
      inst.isUnconditionalBranch = true;
    } else if (condBranches.contains(mnem)) {
      inst.isConditionalBranch = true;
    } else if (retMnemonics.contains(mnem)) {
      inst.isRet = true;
    }
    if (inst.isUnconditionalBranch || inst.isConditionalBranch) {
      inst.targetAddr = extractLastHexTarget(operands);
    }
    out.addrToLine[addr] = i;
    out.lineToAddr[i] = addr;
    instructions.append(inst);

    if (callMnemonics.contains(mnem)) {
      const uint64_t toAddr = extractLastHexTarget(operands);
      const int angOpen = operands.indexOf(QLatin1Char('<'));
      const int angClose = (angOpen >= 0) ? findClosingDisasmSymbolAngle(operands, angOpen) : -1;
      const QString calleeSym =
          (angClose > angOpen) ? operands.mid(angOpen + 1, angClose - angOpen - 1) : QString();
      out.xrefs.append(XrefRecord{addr, toAddr, QStringLiteral("CALL"), mnem, inst.rawLine, calleeSym});
    } else if (inst.isUnconditionalBranch || inst.isConditionalBranch) {
      out.xrefs.append(XrefRecord{addr,
                                  inst.targetAddr,
                                  inst.isUnconditionalBranch ? QStringLiteral("JMP") : QStringLiteral("CJMP"),
                                  mnem,
                                  inst.rawLine,
                                  QString()});
    } else if (const auto ripMatch = ripRegex.match(operands); ripMatch.hasMatch()) {
      const uint64_t offset = ripMatch.captured(2).toULongLong(nullptr, 16);
      pendingRipXrefs.append(PendingRipXref{static_cast<int>(instructions.size()) - 1,
                                            addr,
                                            ripMatch.captured(1) == QStringLiteral("+"),
                                            offset,
                                            mnem,
                                            inst.rawLine});
    }
  }

  for (const auto& p : pendingRipXrefs) {
    const uint64_t ripBase =
        (p.instIdx >= 0 && p.instIdx + 1 < instructions.size()) ? instructions[p.instIdx + 1].address : (p.addr + 7);
    const uint64_t eff = p.isAdd ? (ripBase + p.offset) : (ripBase - p.offset);
    out.xrefs.append(XrefRecord{p.addr, eff, QStringLiteral("DATA"), p.mnem, p.rawLine, QString()});
  }

  finalizeCfgFromParsedInstructions(instructions, out);
  return out;
}

DisassemblyCfgBuildResult buildDisassemblyCfg(
    const QVector<gridlock::core::DecodedInstruction>& decodedInstructions,
    const QString& currentActiveSymbol,
    const QStringList& formattedLines) {
  DisassemblyCfgBuildResult out;
  out.activeSymbol = currentActiveSymbol;
  if (decodedInstructions.isEmpty()) return out;

  static const QRegularExpression ripRegex(QStringLiteral("\\[rip\\s*([+-])\\s*(0x[0-9a-fA-F]+)\\]"));
  QHash<uint64_t, std::pair<int, QString>> lineByAddr;
  if (!formattedLines.isEmpty()) {
    lineByAddr.reserve(formattedLines.size());
    for (int i = 0; i < formattedLines.size(); ++i) {
      uint64_t addr = 0;
      QString sym;
      if (splitDisassemblyLineText(formattedLines[i], &addr, &sym, nullptr, nullptr)) {
        lineByAddr.insert(addr, {i, formattedLines[i].trimmed()});
        if (out.activeSymbol.isEmpty() && !sym.isEmpty()) out.activeSymbol = QStringLiteral("sym.") + sym;
      }
    }
  }

  QVector<ParsedCfgInst> instructions;
  instructions.reserve(decodedInstructions.size());
  const uint64_t baseAddr = decodedInstructions.first().address;
  const QString symTag = out.activeSymbol.startsWith(QStringLiteral("sym."))
                             ? out.activeSymbol.mid(4)
                             : (out.activeSymbol.isEmpty() ? QStringLiteral("entry") : out.activeSymbol);

  for (int i = 0; i < decodedInstructions.size(); ++i) {
    const auto& d = decodedInstructions[i];
    int lineIdx = formattedLines.isEmpty() ? i : -1;
    QString rawLine;
    if (lineByAddr.contains(d.address)) {
      const auto pair = lineByAddr.value(d.address);
      lineIdx = pair.first;
      rawLine = pair.second;
    } else {
      const QString body = d.operands.isEmpty() ? d.mnemonic : (d.mnemonic + QLatin1Char(' ') + d.operands);
      rawLine = QStringLiteral("0x%1 <%2+%3>: %4")
                    .arg(d.address, 8, 16, QChar('0'))
                    .arg(symTag)
                    .arg(d.address >= baseAddr ? (d.address - baseAddr) : 0ULL)
                    .arg(body);
    }

    ParsedCfgInst inst = {
        lineIdx,
        d.address,
        rawLine,
        d.mnemonic,
        d.branchTarget,
        d.isJump && !d.isConditionalJump,
        d.isJump && d.isConditionalJump,
        d.isReturn};
    if (lineIdx >= 0) {
      out.addrToLine[d.address] = lineIdx;
      out.lineToAddr[lineIdx] = d.address;
    }
    instructions.append(inst);

    if (d.isCall) {
      QString calleeSym;
      const int angOpen = rawLine.lastIndexOf(QLatin1Char('<'));
      const int angClose = (angOpen >= 0) ? findClosingDisasmSymbolAngle(rawLine, angOpen) : -1;
      if (angClose > angOpen && angOpen > rawLine.indexOf(QLatin1Char(':'))) {
        calleeSym = rawLine.mid(angOpen + 1, angClose - angOpen - 1);
      }
      out.xrefs.append(XrefRecord{d.address, d.branchTarget, QStringLiteral("CALL"), d.mnemonic, rawLine, calleeSym});
    } else if (d.isJump) {
      out.xrefs.append(XrefRecord{d.address,
                                  d.branchTarget,
                                  d.isConditionalJump ? QStringLiteral("CJMP") : QStringLiteral("JMP"),
                                  d.mnemonic,
                                  rawLine,
                                  QString()});
    } else if (const auto ripMatch = ripRegex.match(d.operands); ripMatch.hasMatch()) {
      const uint64_t offset = ripMatch.captured(2).toULongLong(nullptr, 16);
      const uint64_t nextIp = d.address + static_cast<uint64_t>(std::max<qsizetype>(1, d.bytes.size()));
      const uint64_t eff = (ripMatch.captured(1) == QStringLiteral("+")) ? (nextIp + offset) : (nextIp - offset);
      out.xrefs.append(XrefRecord{d.address, eff, QStringLiteral("DATA"), d.mnemonic, rawLine, QString()});
    }
  }

  finalizeCfgFromParsedInstructions(instructions, out);
  return out;
}

}  // namespace gridlock::ui
