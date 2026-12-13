/**
 * @file SysVAmd64AbiDecoder.cpp
 * @brief Implementation of System V AMD64 ABI entry-argument decoding and type-cast formatting.
 */

#include "SysVAmd64AbiDecoder.hpp"

#include <bit>

#include <QRegularExpression>

namespace gridlock::core::hpc {
namespace {

bool parseHexOrUint64(const QString& raw, uint64_t* outVal) {
  if (!outVal) return false;
  QString tok = raw.trimmed().section(QLatin1Char(' '), 0, 0).trimmed();
  if (tok.isEmpty()) return false;
  bool ok = false;
  if (tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    const uint64_t v = tok.mid(2).toULongLong(&ok, 16);
    if (ok) { *outVal = v; return true; }
    return false;
  }
  const uint64_t v = tok.toULongLong(&ok, 10);
  if (ok) { *outVal = v; return true; }
  return false;
}

bool parseXmmDouble(const QString& raw, double* outDouble, uint64_t* outBits) {
  if (!outDouble) return false;
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) return false;

  // 1. GDB MI structured XMM output: `{v2_double = {3.25, 0.0}}` or `v2_double = {1.5, ...}`
  static const QRegularExpression kV2DoubleRe(
      QStringLiteral("v2_double\\s*=\\s*\\{\\s*([-+]?[0-9]*\\.?[0-9]+(?:[eE][-+]?[0-9]+)?|nan|inf|-inf)"));
  if (const auto m = kV2DoubleRe.match(trimmed); m.hasMatch()) {
    bool ok = false;
    const double d = m.captured(1).toDouble(&ok);
    if (ok) {
      *outDouble = d;
      if (outBits) *outBits = std::bit_cast<uint64_t>(d);
      return true;
    }
  }

  // 2. Raw 64-bit hex bit pattern (e.g. `0x3ff0000000000000` -> 1.0)
  if (trimmed.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    uint64_t bits = 0ULL;
    if (parseHexOrUint64(trimmed, &bits)) {
      *outDouble = std::bit_cast<double>(bits);
      if (outBits) *outBits = bits;
      return true;
    }
  }

  // 3. Direct decimal floating-point string (e.g. `-2.5`)
  bool ok = false;
  const double d = trimmed.section(QLatin1Char(' '), 0, 0).toDouble(&ok);
  if (ok) {
    *outDouble = d;
    if (outBits) *outBits = std::bit_cast<uint64_t>(d);
    return true;
  }
  return false;
}

QString lookupCaseInsensitive(const QHash<QString, QString>& regs, const QString& key) {
  if (const auto it = regs.constFind(key); it != regs.constEnd()) return it.value();
  for (auto it = regs.constBegin(); it != regs.constEnd(); ++it) {
    if (it.key().compare(key, Qt::CaseInsensitive) == 0) return it.value();
  }
  return QString();
}

}  // namespace

QVector<AbiArgumentSlot> SysVAmd64AbiDecoder::decodeArguments(const QHash<QString, QString>& registers) {
  struct SlotDef {
    const char* role;
    const char* reg;
    bool isFloat;
  };
  static constexpr SlotDef kSlots[] = {
      {"this / arg0", "rdi", false},
      {"arg1", "rsi", false},
      {"arg2", "rdx", false},
      {"arg3", "rcx", false},
      {"arg4", "r8", false},
      {"arg5", "r9", false},
      {"fp0", "xmm0", true},
      {"fp1", "xmm1", true},
      {"fp2", "xmm2", true},
      {"fp3", "xmm3", true},
  };

  QVector<AbiArgumentSlot> out;
  out.reserve(static_cast<qsizetype>(std::size(kSlots)));
  for (const auto& def : kSlots) {
    AbiArgumentSlot slot;
    slot.roleLabel = QString::fromLatin1(def.role);
    slot.regName = QString::fromLatin1(def.reg);
    slot.isFloat = def.isFloat;
    const QString raw = lookupCaseInsensitive(registers, slot.regName).trimmed();
    slot.rawHex = raw;

    if (raw.isEmpty()) {
      slot.decodedSummary = QStringLiteral("<unavailable>");
    } else if (def.isFloat) {
      uint64_t bits = 0ULL;
      double dval = 0.0;
      if (parseXmmDouble(raw, &dval, &bits)) {
        slot.validNumeric = true;
        slot.doubleVal = dval;
        slot.uintVal = bits;
        slot.intVal = static_cast<int64_t>(bits);
        slot.decodedSummary = QStringLiteral("%1 (0x%2)").arg(dval, 0, 'g', 10).arg(bits, 16, 16, QLatin1Char('0'));
      } else {
        slot.decodedSummary = raw;
      }
    } else {
      uint64_t uval = 0ULL;
      if (parseHexOrUint64(raw, &uval)) {
        slot.validNumeric = true;
        slot.uintVal = uval;
        slot.intVal = static_cast<int64_t>(uval);
        slot.looksLikePointer = isLikelyPointer(uval);
        if (slot.looksLikePointer) {
          slot.decodedSummary = QStringLiteral("0x%1 [ptr]").arg(uval, 12, 16, QLatin1Char('0'));
        } else if (slot.intVal < 0) {
          slot.decodedSummary = QStringLiteral("0x%1 (%2 / %3u)")
                                    .arg(uval, 0, 16)
                                    .arg(slot.intVal)
                                    .arg(uval);
        } else {
          slot.decodedSummary = QStringLiteral("0x%1 (%2)").arg(uval, 0, 16).arg(uval);
        }
      } else {
        slot.decodedSummary = raw;
      }
    }
    out.append(std::move(slot));
  }
  return out;
}

QString SysVAmd64AbiDecoder::formatCastExpression(const QString& typeName, const QString& regName) {
  const QString cleanType = typeName.trimmed();
  QString cleanReg = regName.trimmed().toLower();
  if (cleanReg.startsWith(QLatin1Char('$'))) cleanReg = cleanReg.mid(1).trimmed();
  if (cleanType.isEmpty() || cleanReg.isEmpty() ||
      cleanType.contains(QChar('\0')) || cleanType.contains(QLatin1Char('\n')) || cleanType.contains(QLatin1Char('\r')) ||
      cleanReg.contains(QChar('\0')) || cleanReg.contains(QLatin1Char('\n')) || cleanReg.contains(QLatin1Char('\r'))) {
    return QString();
  }
  return QStringLiteral("*(%1*)$%2").arg(cleanType, cleanReg);
}

bool SysVAmd64AbiDecoder::isStrippedOrSourcelessFrame(const QString& filePath, int line) noexcept {
  const QStringView trimmed = QStringView(filePath).trimmed();
  return trimmed.isEmpty() || trimmed == QLatin1String("??") || line <= 0;
}

}  // namespace gridlock::core::hpc
