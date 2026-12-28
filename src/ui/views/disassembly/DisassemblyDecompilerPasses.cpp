/**
 * @file DisassemblyDecompilerPasses.cpp
 * @brief Heuristic Pseudo-C / Pseudocode instruction lifting and validated binary instruction patching.
 *
 * Lifts decoded basic-block instructions and CFG targets into honest, traceable
 * heuristic pseudo-code (never fabricating unknown signatures or loop bounds, and
 * preserving unrecognized opcodes as address-annotated comments), plus validated
 * hex/NOP instruction patching, listing substitution, and patch rollback.
 */

#include "DisassemblyView.hpp"
#include "DisassemblyCfgBuilder.hpp"

#include <algorithm>
#include <cstdint>

#include <QInputDialog>
#include <QLineEdit>
#include <QHash>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>

namespace gridlock::ui {

namespace {

QString stripInlineAsmComment(const QString& text) {
  const int semi = text.indexOf(QLatin1Char(';'));
  return (semi >= 0) ? text.left(semi).trimmed() : text.trimmed();
}

QString formatOperandExpr(const QString& rawOp) {
  QString op = stripInlineAsmComment(rawOp);
  static const QRegularExpression ptrQualRe(
      QStringLiteral("\\b(?:qword|dword|word|byte|xmmword|ymmword|zmmword|tbyte)\\s+ptr\\s+"),
      QRegularExpression::CaseInsensitiveOption);
  op.replace(ptrQualRe, QString());

  static const QRegularExpression stackRefRe(
      QStringLiteral("\\[rbp-0x([0-9a-fA-F]+)\\]"), QRegularExpression::CaseInsensitiveOption);
  QRegularExpressionMatchIterator it = stackRefRe.globalMatch(op);
  QString out;
  qsizetype lastPos = 0;
  while (it.hasNext()) {
    const QRegularExpressionMatch m = it.next();
    out += op.mid(lastPos, m.capturedStart(0) - lastPos);
    out += QStringLiteral("var_%1h").arg(m.captured(1).toLower());
    lastPos = m.capturedEnd(0);
  }
  out += op.mid(lastPos);
  return out.trimmed();
}

QStringList splitAsmOperands(const QString& ops) {
  const QString clean = stripInlineAsmComment(ops);
  QStringList parts;
  int bracketDepth = 0;
  int parenDepth = 0;
  int angleDepth = 0;
  qsizetype start = 0;
  for (qsizetype i = 0; i < clean.size(); ++i) {
    const QChar c = clean[i];
    if (c == QLatin1Char('[')) ++bracketDepth;
    else if (c == QLatin1Char(']') && bracketDepth > 0) --bracketDepth;
    else if (c == QLatin1Char('(')) ++parenDepth;
    else if (c == QLatin1Char(')') && parenDepth > 0) --parenDepth;
    else if (c == QLatin1Char('<')) ++angleDepth;
    else if (c == QLatin1Char('>') && angleDepth > 0) --angleDepth;
    else if (c == QLatin1Char(',') && bracketDepth == 0 && parenDepth == 0 && angleDepth == 0) {
      parts.append(clean.mid(start, i - start).trimmed());
      start = i + 1;
    }
  }
  const QString tail = clean.mid(start).trimmed();
  if (!tail.isEmpty()) parts.append(tail);
  return parts;
}

bool isReturnValueRegister(const QString& expr) {
  const QString low = expr.trimmed().toLower();
  return low == QLatin1String("rax") || low == QLatin1String("eax") ||
         low == QLatin1String("ax") || low == QLatin1String("al") ||
         low == QLatin1String("xmm0") || low == QLatin1String("ymm0") ||
         low == QLatin1String("x0") || low == QLatin1String("w0") ||
         low == QLatin1String("d0") || low == QLatin1String("s0");
}

QString extractCallTargetName(const QString& operands) {
  static const QRegularExpression callSymRe(
      QStringLiteral("<([^+>]+?)(?:@plt)?(?:\\+(?:0x[0-9a-fA-F]+|\\d+))?>"));
  if (const QRegularExpressionMatch cm = callSymRe.match(operands); cm.hasMatch()) {
    return cm.captured(1).trimmed();
  }
  static const QRegularExpression hexRe(QStringLiteral("(0x[0-9a-fA-F]+)"));
  if (const QRegularExpressionMatch hm = hexRe.match(operands); hm.hasMatch()) {
    return QStringLiteral("sub_%1").arg(hm.captured(1).mid(2).toLower());
  }
  const QString expr = formatOperandExpr(operands);
  return expr.isEmpty() ? QStringLiteral("unknown_target") : QStringLiteral("(*%1)").arg(expr);
}

uint64_t extractTargetAddress(const QString& operands, uint64_t cfgTarget) {
  if (cfgTarget != 0ULL) return cfgTarget;
  QString clean = stripInlineAsmComment(operands);
  if (const int ang = clean.indexOf(QLatin1Char('<')); ang >= 0) {
    clean = clean.left(ang);
  }
  static const QRegularExpression hexRe(QStringLiteral("(0x[0-9a-fA-F]+)"));
  uint64_t target = 0ULL;
  auto it = hexRe.globalMatch(clean);
  while (it.hasNext()) {
    bool ok = false;
    const uint64_t parsed = it.next().captured(1).toULongLong(&ok, 16);
    if (ok) target = parsed;
  }
  return target;
}

QString conditionalOpForBranch(const QString& mnem) {
  if (mnem == QLatin1String("je") || mnem == QLatin1String("jz") || mnem == QLatin1String("b.eq")) {
    return QStringLiteral("==");
  }
  if (mnem == QLatin1String("jne") || mnem == QLatin1String("jnz") || mnem == QLatin1String("b.ne")) {
    return QStringLiteral("!=");
  }
  if (mnem == QLatin1String("jg") || mnem == QLatin1String("jnle") || mnem == QLatin1String("b.gt") ||
      mnem == QLatin1String("ja") || mnem == QLatin1String("jnbe") || mnem == QLatin1String("b.hi")) {
    return QStringLiteral(">");
  }
  if (mnem == QLatin1String("jge") || mnem == QLatin1String("jnl") || mnem == QLatin1String("b.ge") ||
      mnem == QLatin1String("jae") || mnem == QLatin1String("jnb") || mnem == QLatin1String("jnc") ||
      mnem == QLatin1String("b.hs") || mnem == QLatin1String("b.cs")) {
    return QStringLiteral(">=");
  }
  if (mnem == QLatin1String("jl") || mnem == QLatin1String("jnge") || mnem == QLatin1String("b.lt") ||
      mnem == QLatin1String("jb") || mnem == QLatin1String("jnae") || mnem == QLatin1String("jc") ||
      mnem == QLatin1String("b.lo") || mnem == QLatin1String("b.cc")) {
    return QStringLiteral("<");
  }
  if (mnem == QLatin1String("jle") || mnem == QLatin1String("jng") || mnem == QLatin1String("b.le") ||
      mnem == QLatin1String("jbe") || mnem == QLatin1String("jna") || mnem == QLatin1String("b.ls")) {
    return QStringLiteral("<=");
  }
  return QString();
}

QString formatFallbackComment(uint64_t instAddr, const QString& mnem, const QString& operands,
                              bool isPseudo) {
  const QString body = operands.trimmed().isEmpty() ? mnem : (mnem + QLatin1Char(' ') + operands.trimmed());
  if (isPseudo) {
    return QStringLiteral("  // 0x%1: %2").arg(instAddr, 8, 16, QChar('0')).arg(body);
  }
  return QStringLiteral("  /* 0x%1: %2 */").arg(instAddr, 8, 16, QChar('0')).arg(body);
}

}  // namespace

/**
 * @brief Generates heuristic Pseudo-C / Pseudocode lifted directly from basic-block disassembly.
 *
 * Supports `"C"` (Heuristic Pseudo-C), `"C++"` (Heuristic Pseudo-C++), and `"Pseudocode"` output
 * modes while populating bidirectional `m_decompilerLineToAddr` and `m_addrToDecompilerLine` tables.
 */
QString DisassemblyView::decompileToLanguage(const QString& lang) const {
  const QString normLang = lang.trimmed().isEmpty() ? QStringLiteral("C") : lang.trimmed();
  const bool isCpp = (normLang.compare(QStringLiteral("C++"), Qt::CaseInsensitive) == 0 ||
                      normLang.contains(QStringLiteral("C++"), Qt::CaseInsensitive));
  const bool isPseudo = (normLang.compare(QStringLiteral("Pseudocode"), Qt::CaseInsensitive) == 0 ||
                         normLang.compare(QStringLiteral("Rust"), Qt::CaseInsensitive) == 0 ||
                         normLang.contains(QStringLiteral("Pseudo"), Qt::CaseInsensitive));

  static const QRegularExpression stackVarRe(
      QStringLiteral("\\[rbp-0x([0-9a-fA-F]+)\\]"), QRegularExpression::CaseInsensitiveOption);
  static const QSet<QString> kCallMnems = {
      QStringLiteral("call"),  QStringLiteral("callq"), QStringLiteral("bl"),
      QStringLiteral("blr"),   QStringLiteral("blraa"), QStringLiteral("blraaz"),
      QStringLiteral("blrab"), QStringLiteral("blrabz")};
  static const QSet<QString> kUncondJumpMnems = {
      QStringLiteral("jmp"),   QStringLiteral("jmpq"),  QStringLiteral("b"),
      QStringLiteral("br"),    QStringLiteral("braa"),  QStringLiteral("braaz"),
      QStringLiteral("brab"),  QStringLiteral("brabz"), QStringLiteral("b.al"),
      QStringLiteral("b.nv")};
  static const QSet<QString> kCondJumpMnems = {
      QStringLiteral("je"),   QStringLiteral("jz"),   QStringLiteral("jne"),  QStringLiteral("jnz"),
      QStringLiteral("jg"),   QStringLiteral("jnle"), QStringLiteral("jge"),  QStringLiteral("jnl"),
      QStringLiteral("jl"),   QStringLiteral("jnge"), QStringLiteral("jle"),  QStringLiteral("jng"),
      QStringLiteral("ja"),   QStringLiteral("jnbe"), QStringLiteral("jae"),  QStringLiteral("jnb"),
      QStringLiteral("jnc"),  QStringLiteral("jb"),   QStringLiteral("jnae"), QStringLiteral("jc"),
      QStringLiteral("jbe"),  QStringLiteral("jna"),  QStringLiteral("js"),   QStringLiteral("jns"),
      QStringLiteral("jo"),   QStringLiteral("jno"),  QStringLiteral("cbz"),  QStringLiteral("cbnz"),
      QStringLiteral("b.eq"), QStringLiteral("b.ne"), QStringLiteral("b.cs"), QStringLiteral("b.hs"),
      QStringLiteral("b.cc"), QStringLiteral("b.lo"), QStringLiteral("b.mi"), QStringLiteral("b.pl"),
      QStringLiteral("b.vs"), QStringLiteral("b.vc"), QStringLiteral("b.hi"), QStringLiteral("b.ls"),
      QStringLiteral("b.ge"), QStringLiteral("b.lt"), QStringLiteral("b.gt"), QStringLiteral("b.le")};
  static const QSet<QString> kRetMnems = {
      QStringLiteral("ret"), QStringLiteral("retq"), QStringLiteral("retaa"),
      QStringLiteral("retab"), QStringLiteral("eret")};

  QSet<QString> stackOffsets;
  QHash<QString, uint64_t> stackOffsetFirstAddr;
  for (const DisasmBasicBlock& bb : m_basicBlocks) {
    for (const QString& line : bb.lines) {
      uint64_t lineAddr = bb.startAddress;
      (void)splitDisassemblyLine(line, &lineAddr, nullptr, nullptr, nullptr);
      auto it = stackVarRe.globalMatch(line);
      while (it.hasNext()) {
        const QString off = it.next().captured(1).toLower();
        stackOffsets.insert(off);
        if (!stackOffsetFirstAddr.contains(off)) stackOffsetFirstAddr.insert(off, lineAddr);
      }
    }
  }

  QStringList sortedOffsets = stackOffsets.values();
  std::sort(sortedOffsets.begin(), sortedOffsets.end(), [](const QString& a, const QString& b) {
    bool okA = false, okB = false;
    const uint64_t va = a.toULongLong(&okA, 16);
    const uint64_t vb = b.toULongLong(&okB, 16);
    return (okA && okB) ? (va < vb) : (a < b);
  });

  m_decompilerLineToAddr.clear();
  m_addrToDecompilerLine.clear();
  if (m_basicBlocks.isEmpty() && m_baseDisassembly.trimmed().isEmpty()) return QString();

  QStringList out;
  auto emitLine = [&](const QString& text, uint64_t addr, bool isPrimaryStmt) {
    out << text;
    const int lineNum = out.size();
    if (addr != 0ULL) {
      m_decompilerLineToAddr.insert(lineNum, addr);
      if (isPrimaryStmt || !m_addrToDecompilerLine.contains(addr)) {
        m_addrToDecompilerLine.insert(addr, lineNum);
      }
    }
  };

  const uint64_t entryAddr = m_basicBlocks.isEmpty() ? m_currentAddress : m_basicBlocks.first().startAddress;
  const QString symName = m_activeSymbol.isEmpty()
                              ? QStringLiteral("sub_%1").arg(entryAddr, 0, 16)
                              : m_activeSymbol;
  const QString semi = isPseudo ? QString() : QStringLiteral(";");

  if (isPseudo) {
    emitLine(QStringLiteral("// Heuristic Pseudocode (lifted from disassembly; not full SSA/type-recovered decompilation)"),
             entryAddr, false);
    emitLine(QStringLiteral("// Symbol: %1").arg(symName), entryAddr, false);
    emitLine(QStringLiteral("proc %1(...):").arg(symName), entryAddr, true);
    for (const QString& off : sortedOffsets) {
      emitLine(QStringLiteral("  local var_%1h  // observed stack slot [rbp-0x%1]").arg(off),
               stackOffsetFirstAddr.value(off, entryAddr), false);
    }
  } else {
    emitLine(isCpp ? QStringLiteral("// Heuristic Pseudo-C++ (lifted from disassembly; not full SSA/type-recovered decompilation)")
                   : QStringLiteral("// Heuristic Pseudo-C (lifted from disassembly; not full SSA/type-recovered decompilation)"),
             entryAddr, false);
    emitLine(QStringLiteral("// Symbol: %1").arg(symName), entryAddr, false);
    emitLine(QStringLiteral("/* unknown signature */ %1(...) {").arg(symName), entryAddr, true);
    for (const QString& off : sortedOffsets) {
      emitLine(isCpp ? QStringLiteral("  std::uint64_t var_%1h; // observed stack slot [rbp-0x%1]").arg(off)
                     : QStringLiteral("  uint64_t var_%1h; /* observed stack slot [rbp-0x%1] */").arg(off),
               stackOffsetFirstAddr.value(off, entryAddr), false);
    }
  }

  QString lastRetReg;

  for (int bbIdx = 0; bbIdx < m_basicBlocks.size(); ++bbIdx) {
    const DisasmBasicBlock& bb = m_basicBlocks[bbIdx];
    const QVector<uint64_t> inXrefs = xrefsToAddress(bb.startAddress);
    if (!inXrefs.isEmpty()) {
      QStringList callerStrs;
      for (uint64_t cAddr : inXrefs) callerStrs << QStringLiteral("0x%1 (jmp)").arg(cAddr, 8, 16, QChar('0'));
      emitLine(QStringLiteral("  // XREFS TO 0x%1: %2")
                   .arg(bb.startAddress, 8, 16, QChar('0'))
                   .arg(callerStrs.join(QStringLiteral(", "))),
               bb.startAddress, false);
    }
    emitLine(QStringLiteral("loc_0x%1:").arg(bb.startAddress, 8, 16, QChar('0')), bb.startAddress, false);

    QString lastCmpLhs;
    QString lastCmpRhs;
    bool lastWasTest = false;

    for (const QString& instLine : bb.lines) {
      uint64_t instAddr = bb.startAddress;
      QString sym, mnem, operands;
      if (!splitDisassemblyLine(instLine, &instAddr, &sym, &mnem, &operands)) {
        emitLine(formatFallbackComment(instAddr, QString(), instLine.trimmed(), isPseudo), instAddr, false);
        continue;
      }

      const QStringList ops = splitAsmOperands(operands);

      if (kCallMnems.contains(mnem)) {
        const QString target = extractCallTargetName(operands);
        emitLine(isPseudo ? QStringLiteral("  call %1(...)").arg(target)
                          : QStringLiteral("  %1(...);").arg(target),
                 instAddr, true);
        lastCmpLhs.clear();
        lastCmpRhs.clear();
        continue;
      }

      if (mnem == QLatin1String("cmp") || mnem == QLatin1String("cmpq") ||
          mnem == QLatin1String("cmpl") || mnem == QLatin1String("cmpw") ||
          mnem == QLatin1String("cmpb") || mnem == QLatin1String("cmn") ||
          mnem == QLatin1String("test") || mnem == QLatin1String("testq") ||
          mnem == QLatin1String("testl") || mnem == QLatin1String("testw") ||
          mnem == QLatin1String("testb") || mnem == QLatin1String("tst")) {
        if (ops.size() >= 2) {
          lastCmpLhs = formatOperandExpr(ops[0]);
          lastCmpRhs = formatOperandExpr(ops[1]);
          lastWasTest = mnem.startsWith(QLatin1String("test")) || mnem == QLatin1String("tst");
        }
        emitLine(formatFallbackComment(instAddr, mnem, stripInlineAsmComment(operands), isPseudo), instAddr, true);
        continue;
      }

      if (kCondJumpMnems.contains(mnem)) {
        const uint64_t targetAddr = extractTargetAddress(operands, bb.trueTarget);
        const QString targetLbl = (targetAddr != 0ULL)
                                      ? QStringLiteral("loc_0x%1").arg(targetAddr, 8, 16, QChar('0'))
                                      : formatOperandExpr(operands);
        QString cond;
        if ((mnem == QLatin1String("cbz") || mnem == QLatin1String("cbnz")) && !ops.isEmpty()) {
          const QString reg = formatOperandExpr(ops[0]);
          cond = QStringLiteral("%1 %2 0").arg(reg, mnem == QLatin1String("cbz") ? QStringLiteral("==")
                                                                                : QStringLiteral("!="));
        } else {
          const QString cmpOp = conditionalOpForBranch(mnem);
          if (!cmpOp.isEmpty() && !lastCmpLhs.isEmpty() && !lastCmpRhs.isEmpty()) {
            if (lastWasTest) {
              cond = (lastCmpLhs == lastCmpRhs)
                         ? QStringLiteral("%1 %2 0").arg(lastCmpLhs, cmpOp)
                         : QStringLiteral("(%1 & %2) %3 0").arg(lastCmpLhs, lastCmpRhs, cmpOp);
            } else {
              cond = QStringLiteral("%1 %2 %3").arg(lastCmpLhs, cmpOp, lastCmpRhs);
            }
          } else {
            cond = QStringLiteral("flags_%1()").arg(QString(mnem).replace(QLatin1Char('.'), QLatin1Char('_')));
          }
        }
        emitLine(QStringLiteral("  if (%1) goto %2%3").arg(cond, targetLbl, semi), instAddr, true);
        continue;
      }

      if (kUncondJumpMnems.contains(mnem)) {
        const uint64_t targetAddr = extractTargetAddress(operands, bb.trueTarget);
        if (targetAddr != 0ULL) {
          emitLine(QStringLiteral("  goto loc_0x%1%2").arg(targetAddr, 8, 16, QChar('0')).arg(semi),
                   instAddr, true);
        } else {
          const QString targetExpr = formatOperandExpr(operands);
          emitLine(isPseudo ? QStringLiteral("  goto *(%1)  // indirect branch").arg(targetExpr)
                            : QStringLiteral("  goto *(%1); /* indirect branch */").arg(targetExpr),
                   instAddr, true);
        }
        continue;
      }

      if (kRetMnems.contains(mnem)) {
        if (!lastRetReg.isEmpty()) {
          emitLine(QStringLiteral("  return %1%2").arg(lastRetReg, semi), instAddr, true);
        } else {
          emitLine(QStringLiteral("  return%1").arg(semi), instAddr, true);
        }
        continue;
      }

      if ((mnem == QLatin1String("mov") || mnem == QLatin1String("movq") ||
           mnem == QLatin1String("movl") || mnem == QLatin1String("movw") ||
           mnem == QLatin1String("movb") || mnem == QLatin1String("movzx") ||
           mnem == QLatin1String("movsx") || mnem == QLatin1String("movsxd") ||
           mnem == QLatin1String("movabs")) &&
          ops.size() == 2) {
        const QString dst = formatOperandExpr(ops[0]);
        const QString src = formatOperandExpr(ops[1]);
        if (isReturnValueRegister(dst)) lastRetReg = dst;
        emitLine(QStringLiteral("  %1 = %2%3").arg(dst, src, semi), instAddr, true);
        continue;
      }

      if ((mnem == QLatin1String("lea") || mnem == QLatin1String("leaq") ||
           mnem == QLatin1String("leal")) &&
          ops.size() == 2) {
        const QString dst = formatOperandExpr(ops[0]);
        const QString src = formatOperandExpr(ops[1]);
        if (isReturnValueRegister(dst)) lastRetReg = dst;
        emitLine(QStringLiteral("  %1 = &(%2)%3").arg(dst, src, semi), instAddr, true);
        continue;
      }

      if ((mnem == QLatin1String("xor") || mnem == QLatin1String("xorl") ||
           mnem == QLatin1String("xorq") || mnem == QLatin1String("eor")) &&
          ops.size() >= 2) {
        const QString dst = formatOperandExpr(ops[0]);
        const QString src1 = formatOperandExpr(ops[1]);
        if (isReturnValueRegister(dst)) lastRetReg = dst;
        if (ops.size() == 2) {
          if (dst.compare(src1, Qt::CaseInsensitive) == 0) {
            emitLine(QStringLiteral("  %1 = 0%2").arg(dst, semi), instAddr, true);
          } else {
            emitLine(QStringLiteral("  %1 ^= %2%3").arg(dst, src1, semi), instAddr, true);
          }
        } else {
          const QString src2 = formatOperandExpr(ops[2]);
          emitLine(QStringLiteral("  %1 = %2 ^ %3%4").arg(dst, src1, src2, semi), instAddr, true);
        }
        continue;
      }

      auto binaryOpForMnem = [](const QString& m) -> QString {
        if (m == QLatin1String("add") || m == QLatin1String("addq") || m == QLatin1String("addl") ||
            m == QLatin1String("adds")) return QStringLiteral("+");
        if (m == QLatin1String("sub") || m == QLatin1String("subq") || m == QLatin1String("subl") ||
            m == QLatin1String("subs")) return QStringLiteral("-");
        if (m == QLatin1String("imul") || m == QLatin1String("mul")) return QStringLiteral("*");
        if (m == QLatin1String("and") || m == QLatin1String("andq") || m == QLatin1String("andl") ||
            m == QLatin1String("ands")) return QStringLiteral("&");
        if (m == QLatin1String("or") || m == QLatin1String("orq") || m == QLatin1String("orl") ||
            m == QLatin1String("orr")) return QStringLiteral("|");
        if (m == QLatin1String("shl") || m == QLatin1String("sal") || m == QLatin1String("lsl")) {
          return QStringLiteral("<<");
        }
        if (m == QLatin1String("shr") || m == QLatin1String("sar") || m == QLatin1String("lsr") ||
            m == QLatin1String("asr")) {
          return QStringLiteral(">>");
        }
        return QString();
      };
      if (const QString binOp = binaryOpForMnem(mnem); !binOp.isEmpty() && ops.size() >= 2) {
        const QString dst = formatOperandExpr(ops[0]);
        if (dst.compare(QLatin1String("rsp"), Qt::CaseInsensitive) == 0 ||
            dst.compare(QLatin1String("sp"), Qt::CaseInsensitive) == 0) {
          emitLine(formatFallbackComment(instAddr, mnem, stripInlineAsmComment(operands), isPseudo),
                   instAddr, true);
          continue;
        }
        if (isReturnValueRegister(dst)) lastRetReg = dst;
        if (ops.size() == 2) {
          const QString rhs = formatOperandExpr(ops[1]);
          emitLine(QStringLiteral("  %1 %2= %3%4").arg(dst, binOp, rhs, semi), instAddr, true);
        } else {
          const QString s1 = formatOperandExpr(ops[1]);
          const QString s2 = formatOperandExpr(ops[2]);
          emitLine(QStringLiteral("  %1 = %2 %3 %4%5").arg(dst, s1, binOp, s2, semi), instAddr, true);
        }
        continue;
      }

      if ((mnem == QLatin1String("inc") || mnem == QLatin1String("dec") ||
           mnem == QLatin1String("neg") || mnem == QLatin1String("not")) &&
          ops.size() == 1) {
        const QString dst = formatOperandExpr(ops[0]);
        if (isReturnValueRegister(dst)) lastRetReg = dst;
        if (mnem == QLatin1String("inc")) emitLine(QStringLiteral("  %1 += 1%2").arg(dst, semi), instAddr, true);
        else if (mnem == QLatin1String("dec")) emitLine(QStringLiteral("  %1 -= 1%2").arg(dst, semi), instAddr, true);
        else if (mnem == QLatin1String("neg")) emitLine(QStringLiteral("  %1 = -%1%2").arg(dst, semi), instAddr, true);
        else emitLine(QStringLiteral("  %1 = ~%1%2").arg(dst, semi), instAddr, true);
        continue;
      }

      // Preserve frame setup and all unrecognized instructions as traceable address-annotated comments.
      emitLine(formatFallbackComment(instAddr, mnem, stripInlineAsmComment(operands), isPseudo),
               instAddr, true);
    }
  }

  if (!isPseudo && !out.isEmpty()) {
    const uint64_t endAddr = m_basicBlocks.isEmpty() ? m_currentAddress : m_basicBlocks.last().endAddress;
    emitLine(QStringLiteral("}"), endAddr, false);
  }
  return out.join('\n');
}

/** @brief Splices live instruction patches into the base assembly code listing. */
QString DisassemblyView::applyPatchesToListing(const QString& rawCode) const {
  if (m_patchedInstructions.isEmpty()) return rawCode;
  static const QRegularExpression prefixAddrRe(QStringLiteral("^(\\s*(?:=>\\s*)?(0x[0-9a-fA-F]+))"));

  QStringList lines = rawCode.split('\n');
  for (QString& line : lines) {
    const QRegularExpressionMatch match = prefixAddrRe.match(line);
    if (!match.hasMatch()) continue;
    bool ok = false;
    const uint64_t addr = match.captured(2).toULongLong(&ok, 16);
    if (!ok || !m_patchedInstructions.contains(addr)) continue;

    int pos = match.capturedEnd(0);
    while (pos < line.size() && line[pos].isSpace()) ++pos;
    if (pos < line.size() && line[pos] == QLatin1Char('<')) {
      const int closeIdx = findClosingDisasmSymbolAngle(line, pos);
      if (closeIdx > pos) pos = closeIdx + 1;
    }
    while (pos < line.size() && line[pos].isSpace()) ++pos;
    if (pos < line.size() && line[pos] == QLatin1Char(':')) ++pos;
    while (pos < line.size() && line[pos].isSpace()) ++pos;

    const QString prefix = line.left(pos);
    const int semiIdx = line.indexOf(QLatin1Char(';'), pos);
    const QString suffix = (semiIdx >= 0) ? line.mid(semiIdx) : QString();
    line = prefix + m_patchedInstructions.value(addr) + QStringLiteral("  ; [PATCHED]") + suffix;
  }
  return lines.join('\n');
}

bool DisassemblyView::validatePatchBytes(const QString& spec, QByteArray* outBytes,
                                         int targetInstLen, QString* outDiagnostic) {
  const QString trimmed = spec.trimmed();
  if (trimmed.isEmpty()) {
    if (outDiagnostic) *outDiagnostic = QStringLiteral("Patch specification cannot be empty.");
    return false;
  }
  static const QRegularExpression nopRe(QStringLiteral("^nop(?:\\s+(\\d+))?$"), QRegularExpression::CaseInsensitiveOption);
  if (const auto m = nopRe.match(trimmed); m.hasMatch()) {
    int count = (targetInstLen > 0) ? targetInstLen : 1;
    if (!m.captured(1).isEmpty()) {
      bool ok = false; count = m.captured(1).toInt(&ok);
      if (!ok || count < 1 || count > 64) {
        if (outDiagnostic) *outDiagnostic = QStringLiteral("NOP repeat count must be between 1 and 64 bytes.");
        return false;
      }
    }
    QByteArray bytes(count, '\x90');
    if (targetInstLen > 0 && bytes.size() != targetInstLen && outDiagnostic) {
      *outDiagnostic = QStringLiteral("NOP count (%1) differs from %2-byte target instruction.").arg(bytes.size()).arg(targetInstLen);
    }
    if (outBytes) *outBytes = bytes;
    return true;
  }
  static const QRegularExpression hexTokRe(QStringLiteral("^(?:0x)?([0-9a-fA-F]+)$"), QRegularExpression::CaseInsensitiveOption);
  QByteArray bytes;
  for (const QString& tok : trimmed.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts)) {
    const auto hm = hexTokRe.match(tok);
    if (!hm.hasMatch() || (hm.captured(1).size() % 2) != 0) {
      if (outDiagnostic) *outDiagnostic = QStringLiteral("Invalid token '%1': enter hex bytes (e.g. '31 c0 90') or 'nop [N]'.").arg(tok);
      return false;
    }
    bytes.append(QByteArray::fromHex(hm.captured(1).toLatin1()));
  }
  if (bytes.isEmpty()) return false;
  if (targetInstLen > 0 && bytes.size() < targetInstLen) {
    const int pad = targetInstLen - bytes.size();
    bytes.append(QByteArray(pad, '\x90'));
    if (outDiagnostic) *outDiagnostic = QStringLiteral("Auto-padded %1 trailing NOP byte(s) to match %2-byte instruction.").arg(pad).arg(targetInstLen);
  } else if (targetInstLen > 0 && bytes.size() > targetInstLen && outDiagnostic) {
    *outDiagnostic = QStringLiteral("Patch length (%1 bytes) exceeds %2-byte instruction at target address.").arg(bytes.size()).arg(targetInstLen);
  }
  if (outBytes) *outBytes = bytes;
  return true;
}

bool DisassemblyView::promptPatchInstructionDialog(uint64_t address) {
  const int instLen = instructionByteLength(address);
  const QString defSpec = (instLen > 1) ? QStringLiteral("nop %1").arg(instLen) : QStringLiteral("nop");
  bool ok = false;
  const QString raw = QInputDialog::getText(
      this, tr("Patch Instruction"),
      tr("Hex machine bytes (e.g. '31 c0 90') or 'nop [N]' for 0x%1%2:")
          .arg(address, 8, 16, QChar('0'))
          .arg(instLen > 0 ? tr(" (%1-byte instruction)").arg(instLen) : QString()),
      QLineEdit::Normal, defSpec, &ok);
  if (!ok || raw.trimmed().isEmpty()) return false;
  QByteArray preview; QString diag;
  if (!validatePatchBytes(raw, &preview, instLen, &diag)) {
    QMessageBox::warning(this, tr("Invalid Instruction Patch"), diag);
    return false;
  }
  if (instLen > 0 && preview.size() > instLen &&
      QMessageBox::warning(this, tr("Instruction Length Mismatch"),
                           diag + tr("\n\nApply multi-instruction overwrite anyway?"),
                           QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
    return false;
  }
  return patchInstruction(address, raw);
}

bool DisassemblyView::patchInstruction(uint64_t address, const QString& newInstruction) {
  QByteArray bytes; QString diag;
  if (!validatePatchBytes(newInstruction, &bytes, instructionByteLength(address), &diag)) return false;
  const bool isAllNop = std::all_of(bytes.cbegin(), bytes.cend(), [](char b) { return static_cast<unsigned char>(b) == 0x90U; });
  const QString label = isAllNop ? (bytes.size() > 1 ? QStringLiteral("nop ; x%1").arg(bytes.size()) : QStringLiteral("nop"))
                                 : (QStringLiteral(".byte 0x") + QString::fromLatin1(bytes.toHex(' ').toUpper()).replace(QLatin1Char(' '), QStringLiteral(", 0x")));
  m_patchedInstructions.insert(address, label);
  if (m_revertPatchesBtn) m_revertPatchesBtn->setEnabled(true);
  updateDisassembly(m_baseDisassembly);
  refreshDecompilerView();
  emit instructionPatched(address, bytes);
  emit patchesChanged(true);
  return true;
}

void DisassemblyView::revertAllPatches() {
  if (m_patchedInstructions.isEmpty()) return;
  m_patchedInstructions.clear();
  if (m_revertPatchesBtn) m_revertPatchesBtn->setEnabled(false);
  updateDisassembly(m_baseDisassembly);
  refreshDecompilerView();
  emit patchesReverted();
  emit patchesChanged(false);
}

}  // namespace gridlock::ui
