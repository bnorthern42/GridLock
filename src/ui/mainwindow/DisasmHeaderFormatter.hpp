/**
 * @file DisasmHeaderFormatter.hpp
 * @brief Pure status-bar disassembly / execution telemetry header formatter.
 */

#pragma once

#include <QString>

#include "../../core/hpc/analysis/RegisterCatalog.hpp"

namespace gridlock::ui {

/// @brief Inputs for formatting the status-bar disassembly and execution telemetry banner.
struct DisasmContextHeaderInputs {
  core::hpc::CpuArch arch = core::hpc::CpuArch::Unknown;
  bool debugSessionActive = false;
  int rank = 0;
  QString pcOrSeek;
  QString symbolName;
  QString targetState;
};

/// @brief Returns the canonical lowercase architecture tag (matching `uname -m`) or `"--"` when unknown.
[[nodiscard]] inline QString telemetryArchIdentifier(core::hpc::CpuArch arch) {
  switch (arch) {
    case core::hpc::CpuArch::X86_64:
      return QStringLiteral("x86_64");
    case core::hpc::CpuArch::X86_32:
      return QStringLiteral("i386");
    case core::hpc::CpuArch::AArch64:
      return QStringLiteral("aarch64");
    case core::hpc::CpuArch::Arm32:
      return QStringLiteral("arm");
    case core::hpc::CpuArch::RiscV64:
      return QStringLiteral("riscv64");
    case core::hpc::CpuArch::Unknown:
      break;
  }
  return QStringLiteral("--");
}

/// @brief Sanitizes a debugger or ELF symbol name, rejecting unknown placeholders and repeated `sym.` prefixes.
[[nodiscard]] inline QString sanitizeDisasmSymbolName(const QString& raw) {
  QString sym = raw.trimmed();
  while (sym.startsWith(QLatin1String("sym."), Qt::CaseInsensitive)) {
    sym = sym.mid(4).trimmed();
  }
  if (sym.isEmpty() || sym == QLatin1String("??") ||
      sym.compare(QLatin1String("<unknown>"), Qt::CaseInsensitive) == 0 ||
      sym.compare(QLatin1String("unknown"), Qt::CaseInsensitive) == 0 ||
      sym.compare(QLatin1String("(unknown)"), Qt::CaseInsensitive) == 0) {
    return {};
  }
  return sym;
}

/// @brief Formats the `#cutterStatusTelemetry` header safely without chained `.arg()` substitution hazards.
[[nodiscard]] inline QString formatDisasmContextHeader(const DisasmContextHeaderInputs& in) {
  const QString archText = telemetryArchIdentifier(in.arch);
  const QString pcText = in.pcOrSeek.trimmed().isEmpty() ? QStringLiteral("--") : in.pcOrSeek.trimmed();
  const QString statusText =
      in.targetState.trimmed().isEmpty() ? QStringLiteral("IDLE") : in.targetState.trimmed();
  const QString cleanSym = sanitizeDisasmSymbolName(in.symbolName);

  if (in.debugSessionActive) {
    const QString role = (in.rank == 0) ? QStringLiteral("COORDINATOR") : QStringLiteral("WORKER");
    const bool isRunningMarker =
        pcText.compare(QLatin1String("RUNNING..."), Qt::CaseInsensitive) == 0 ||
        statusText.compare(QLatin1String("RUNNING"), Qt::CaseInsensitive) == 0;
    QString locSegment;
    if (!cleanSym.isEmpty()) {
      locSegment = cleanSym + QStringLiteral(" @ ") + pcText;
    } else if (isRunningMarker) {
      locSegment = pcText;
    } else {
      locSegment = QStringLiteral("<unknown> @ ") + pcText;
    }
    return QStringLiteral("ARCH: ") + archText +
           QStringLiteral(" | [STEPPING: RANK ") + QString::number(in.rank) +
           QStringLiteral("] | RANK ") + QString::number(in.rank) +
           QStringLiteral(" [") + role + QStringLiteral("] | ") +
           locSegment +
           QStringLiteral(" | STATUS: ") + statusText;
  }

  QString seekSegment = QStringLiteral("PC/SEEK: ") + pcText;
  if (!cleanSym.isEmpty()) {
    seekSegment += QStringLiteral(" (") + cleanSym + QLatin1Char(')');
  }
  return QStringLiteral("ARCH: ") + archText +
         QStringLiteral(" | MPI RANK: ") + QString::number(in.rank) +
         QStringLiteral(" | ") + seekSegment +
         QStringLiteral(" | STATUS: ") + statusText;
}

}  // namespace gridlock::ui
