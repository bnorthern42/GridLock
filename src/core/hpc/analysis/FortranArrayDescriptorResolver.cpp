/**
 * @file FortranArrayDescriptorResolver.cpp
 * @brief Implementation of `gfortran` and Intel `ifx`/`ifort` Fortran array descriptor decoding and column-major slicing.
 */

#include "FortranArrayDescriptorResolver.hpp"

#include "../gdb/LanguageExpressionHelper.hpp"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cstring>

namespace gridlock::core::hpc {

namespace {

uint64_t readU64Le(const QByteArray& bytes, qsizetype offset) noexcept {
  if (offset < 0 || bytes.size() - offset < 8) return 0;
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    v |= static_cast<uint64_t>(static_cast<uint8_t>(bytes[offset + i])) << (i * 8);
  }
  return v;
}

int64_t readI64Le(const QByteArray& bytes, qsizetype offset) noexcept {
  return static_cast<int64_t>(readU64Le(bytes, offset));
}

QString gfortranTypeName(uint8_t typeCode, uint64_t elemLen) {
  switch (typeCode) {
    case 1:  // BT_INTEGER
      return QStringLiteral("INTEGER(%1)").arg(elemLen > 0 ? elemLen : 4u);
    case 2:  // BT_REAL
      return QStringLiteral("REAL(%1)").arg(elemLen > 0 ? elemLen : 8u);
    case 3:  // BT_COMPLEX
      return QStringLiteral("COMPLEX(%1)").arg(elemLen >= 2 ? (elemLen / 2u) : 8u);
    case 4:  // BT_LOGICAL
      return QStringLiteral("LOGICAL");
    case 5:  // BT_CHARACTER
      return QStringLiteral("CHARACTER(%1)").arg(elemLen > 0 ? elemLen : 1u);
    case 6:  // BT_DERIVED
      return QStringLiteral("DERIVED(%1B)").arg(elemLen);
    default:
      return QStringLiteral("UNKNOWN(%1B)").arg(elemLen);
  }
}

QString ifxTypeName(uint64_t typeCode, uint64_t elemLen) {
  switch (typeCode) {
    case 1:
      return QStringLiteral("INTEGER(%1)").arg(elemLen > 0 ? elemLen : 4u);
    case 2:
      return QStringLiteral("REAL(%1)").arg(elemLen > 0 ? elemLen : 8u);
    case 3:
      return QStringLiteral("COMPLEX(%1)").arg(elemLen >= 2 ? (elemLen / 2u) : 8u);
    case 4:
      return QStringLiteral("LOGICAL");
    case 5:
      return QStringLiteral("CHARACTER(%1)").arg(elemLen > 0 ? elemLen : 1u);
    default:
      return (elemLen == 8u) ? QStringLiteral("REAL(8)")
                             : ((elemLen == 4u) ? QStringLiteral("REAL(4)")
                                                : QStringLiteral("UNKNOWN(%1B)").arg(elemLen));
  }
}

}  // namespace

bool FortranArrayDescriptor::isZeroSized() const noexcept {
  if (dims.isEmpty()) return true;
  for (const auto& d : dims) {
    if (d.extent() <= 0) return true;
  }
  return false;
}

uint64_t FortranArrayDescriptor::totalElements() const noexcept {
  if (!valid || !allocated || isZeroSized()) return 0u;
  uint64_t total = 1u;
  for (const auto& d : dims) {
    const int64_t ext = d.extent();
    if (ext <= 0) return 0u;
    total *= static_cast<uint64_t>(ext);
  }
  return total;
}

QString FortranArrayDescriptor::boundsSummary() const {
  if (dims.isEmpty()) return QStringLiteral("()");
  QStringList parts;
  parts.reserve(dims.size());
  for (const auto& d : dims) {
    parts << QStringLiteral("%1:%2").arg(d.lowerBound).arg(d.upperBound);
  }
  return QStringLiteral("(%1)").arg(parts.join(QStringLiteral(", ")));
}

QString FortranArrayDescriptor::extentsSummary() const {
  if (dims.isEmpty()) return QStringLiteral("0");
  QStringList parts;
  parts.reserve(dims.size());
  for (const auto& d : dims) {
    parts << QString::number(d.extent());
  }
  return parts.join(QLatin1Char('x'));
}

QString FortranArrayDescriptor::formatSummary() const {
  if (!valid) return {};
  if (!allocated) {
    return QStringLiteral("%1 [unallocated, %2]")
        .arg(elementType.isEmpty() ? QStringLiteral("ARRAY") : elementType,
             FortranArrayDescriptorResolver::abiLabel(abi));
  }
  return QStringLiteral("%1 %2 [%3, col-major, %4]")
      .arg(elementType.isEmpty() ? QStringLiteral("ARRAY") : elementType,
           boundsSummary(),
           extentsSummary(),
           FortranArrayDescriptorResolver::abiLabel(abi));
}

std::optional<int64_t> FortranArrayDescriptor::columnMajorElementOffset(
    const QVector<int64_t>& fortranCoords) const noexcept {
  if (!valid || !allocated || isZeroSized() || fortranCoords.size() != dims.size()) {
    return std::nullopt;
  }
  if (abi != FortranDescriptorAbi::Unknown && baseAddress == 0u) return std::nullopt;
  int64_t offset = 0;
  int64_t runningStride = 1;
  for (int i = 0; i < dims.size(); ++i) {
    const auto& d = dims[i];
    const int64_t coord = fortranCoords[i];
    if (coord < d.lowerBound || coord > d.upperBound) return std::nullopt;
    const int64_t stride = (d.stride != 0) ? d.stride : runningStride;
    offset += (coord - d.lowerBound) * stride;
    runningStride *= (std::max)(int64_t{1}, d.extent());
  }
  return offset;
}

QString FortranArrayDescriptorResolver::abiLabel(FortranDescriptorAbi abi) {
  switch (abi) {
    case FortranDescriptorAbi::Gfortran:
      return QStringLiteral("gfortran");
    case FortranDescriptorAbi::IntelIfx:
      return QStringLiteral("ifx");
    case FortranDescriptorAbi::Unknown:
      break;
  }
  return QStringLiteral("fortran");
}

QString FortranArrayDescriptorResolver::normalizeElementType(const QString& rawType,
                                                             int* outByteSize) {
  const QString low = rawType.trimmed().toLower();
  int bytes = 8;
  QString norm = rawType.trimmed().toUpper();
  if (low.contains(QStringLiteral("double precision")) || low == QLatin1String("real(kind=8)") ||
      low == QLatin1String("real(8)") || low == QLatin1String("real*8")) {
    norm = QStringLiteral("REAL(8)");
    bytes = 8;
  } else if (low == QLatin1String("real(kind=4)") || low == QLatin1String("real(4)") ||
             low == QLatin1String("real*4") || low == QLatin1String("real")) {
    norm = QStringLiteral("REAL(4)");
    bytes = 4;
  } else if (low.contains(QStringLiteral("complex"))) {
    if (low.contains(QLatin1Char('4'))) {
      norm = QStringLiteral("COMPLEX(4)");
      bytes = 8;
    } else {
      norm = QStringLiteral("COMPLEX(8)");
      bytes = 16;
    }
  } else if (low.contains(QStringLiteral("integer"))) {
    if (low.contains(QLatin1Char('8'))) {
      norm = QStringLiteral("INTEGER(8)");
      bytes = 8;
    } else {
      norm = QStringLiteral("INTEGER(4)");
      bytes = 4;
    }
  } else if (low.contains(QStringLiteral("logical"))) {
    norm = QStringLiteral("LOGICAL");
    bytes = 4;
  }
  if (outByteSize) *outByteSize = bytes;
  return norm;
}

FortranArrayDescriptor FortranArrayDescriptorResolver::decodeGfortranDescriptorBytes(
    const QByteArray& rawBytes) {
  FortranArrayDescriptor desc;
  // Minimum header: base_addr(8) + offset(8) + dtype(16) + span(8) = 40 bytes.
  if (rawBytes.size() < 40) return desc;

  const uint64_t baseAddr = readU64Le(rawBytes, 0);
  const uint64_t elemLen = readU64Le(rawBytes, 16);
  const uint8_t rank = static_cast<uint8_t>(rawBytes.at(28));
  const uint8_t typeCode = static_cast<uint8_t>(rawBytes.at(29));

  if (rank == 0 || rank > kMaxFortranRank) return desc;
  const int neededBytes = 40 + static_cast<int>(rank) * 24;
  if (rawBytes.size() < neededBytes) return desc;

  desc.valid = true;
  desc.abi = FortranDescriptorAbi::Gfortran;
  desc.baseAddress = baseAddr;
  desc.allocated = (baseAddr != 0u);
  desc.rank = static_cast<int>(rank);
  desc.elementByteSize = static_cast<int>(elemLen);
  desc.elementType = gfortranTypeName(typeCode, elemLen);

  desc.dims.reserve(desc.rank);
  for (int i = 0; i < desc.rank; ++i) {
    const int dimOff = 40 + i * 24;
    FortranDescriptorDim dim;
    // gfortran GFC_DESCRIPTOR_TYPE stores strides in element units.
    dim.stride = readI64Le(rawBytes, dimOff + 0);
    dim.byteStride = dim.stride * static_cast<int64_t>(elemLen);
    dim.lowerBound = readI64Le(rawBytes, dimOff + 8);
    dim.upperBound = readI64Le(rawBytes, dimOff + 16);
    desc.dims.append(dim);
  }
  return desc;
}

FortranArrayDescriptor FortranArrayDescriptorResolver::decodeIfxDopeVectorBytes(
    const QByteArray& rawBytes) {
  FortranArrayDescriptor desc;
  // Header: base_addr(8) + elem_len(8) + offset(8) + flags(8) + rank(8) + type_code(8) = 48 bytes.
  if (rawBytes.size() < 48) return desc;

  const uint64_t baseAddr = readU64Le(rawBytes, 0);
  const uint64_t elemLen = readU64Le(rawBytes, 8);
  const uint64_t flags = readU64Le(rawBytes, 24);
  const uint64_t rank = readU64Le(rawBytes, 32);
  const uint64_t typeCode = readU64Le(rawBytes, 40);

  if (rank == 0u || rank > static_cast<uint64_t>(kMaxFortranRank)) return desc;
  const int neededBytes = 48 + static_cast<int>(rank) * 24;
  if (rawBytes.size() < neededBytes) return desc;

  desc.valid = true;
  desc.abi = FortranDescriptorAbi::IntelIfx;
  desc.baseAddress = baseAddr;
  desc.allocated = (baseAddr != 0u) && ((flags & 1u) != 0u);
  desc.rank = static_cast<int>(rank);
  desc.elementByteSize = static_cast<int>(elemLen);
  desc.elementType = ifxTypeName(typeCode, elemLen);

  desc.dims.reserve(desc.rank);
  for (int i = 0; i < desc.rank; ++i) {
    const int dimOff = 48 + i * 24;
    const int64_t extent = readI64Le(rawBytes, dimOff + 0);
    const int64_t byteStride = readI64Le(rawBytes, dimOff + 8);
    const int64_t lbound = readI64Le(rawBytes, dimOff + 16);
    FortranDescriptorDim dim;
    dim.lowerBound = lbound;
    dim.upperBound = (extent > 0) ? (lbound + extent - 1) : (lbound - 1);
    // Intel ifx/ifort DopeVector (and CFI_cdesc_t) stores strides in byte units.
    dim.byteStride = byteStride;
    dim.stride = (elemLen > 0u) ? (byteStride / static_cast<int64_t>(elemLen)) : 0;
    desc.dims.append(dim);
  }
  return desc;
}

FortranArrayDescriptor FortranArrayDescriptorResolver::parseFromGdbOutput(
    const QString& typeStr,
    const QString& rawValue) {
  // 1. Check raw gfortran / Intel ifx descriptor struct printouts first.
  const QString val = rawValue.trimmed();
  if (val.contains(QStringLiteral("dtype")) && val.contains(QStringLiteral("dim"))) {
    FortranArrayDescriptor desc;
    desc.abi = FortranDescriptorAbi::Gfortran;
    static const QRegularExpression kBaseRe(QStringLiteral(R"((?:data|base_addr)\s*=\s*(0x[0-9a-fA-F]+))"));
    static const QRegularExpression kElemLenRe(QStringLiteral(R"(elem_len\s*=\s*(\d+))"));
    static const QRegularExpression kTypeRe(QStringLiteral(R"(\btype\s*=\s*(\d+))"));
    static const QRegularExpression kDimRe(
        QStringLiteral(R"(\{\s*stride\s*=\s*(-?\d+)\s*,\s*lbound\s*=\s*(-?\d+)\s*,\s*ubound\s*=\s*(-?\d+)\s*\})"));

    if (const auto bm = kBaseRe.match(val); bm.hasMatch()) {
      desc.baseAddress = bm.captured(1).toULongLong(nullptr, 16);
      desc.allocated = (desc.baseAddress != 0u);
    }
    const uint64_t elemLen = kElemLenRe.match(val).hasMatch()
                                 ? kElemLenRe.match(val).captured(1).toULongLong()
                                 : 8u;
    const uint8_t typeCode = kTypeRe.match(val).hasMatch()
                                 ? static_cast<uint8_t>(kTypeRe.match(val).captured(1).toUInt())
                                 : uint8_t{2};
    desc.elementByteSize = static_cast<int>(elemLen);
    desc.elementType = gfortranTypeName(typeCode, elemLen);

    auto it = kDimRe.globalMatch(val);
    while (it.hasNext() && desc.dims.size() < kMaxFortranRank) {
      const auto dm = it.next();
      const int64_t elemStride = dm.captured(1).toLongLong();
      desc.dims.append(FortranDescriptorDim{dm.captured(2).toLongLong(),
                                            dm.captured(3).toLongLong(),
                                            elemStride,
                                            elemStride * static_cast<int64_t>(elemLen)});
    }
    if (!desc.dims.isEmpty()) {
      desc.rank = static_cast<int>(desc.dims.size());
      desc.valid = true;
      return desc;
    }
  }

  if (val.contains(QStringLiteral("base_addr")) && val.contains(QStringLiteral("extent"))) {
    FortranArrayDescriptor desc;
    desc.abi = FortranDescriptorAbi::IntelIfx;
    static const QRegularExpression kBaseRe(QStringLiteral(R"(base_addr\s*=\s*(0x[0-9a-fA-F]+))"));
    static const QRegularExpression kElemLenRe(QStringLiteral(R"(elem_len\s*=\s*(\d+))"));
    static const QRegularExpression kIfxDimRe(
        QStringLiteral(R"(\{\s*extent\s*=\s*(-?\d+)\s*,\s*(?:byte_stride|sm)\s*=\s*(-?\d+)\s*,\s*(?:lbound|lower_bound)\s*=\s*(-?\d+)\s*\})"));

    if (const auto bm = kBaseRe.match(val); bm.hasMatch()) {
      desc.baseAddress = bm.captured(1).toULongLong(nullptr, 16);
      desc.allocated = (desc.baseAddress != 0u);
    }
    const uint64_t elemLen = kElemLenRe.match(val).hasMatch()
                                 ? kElemLenRe.match(val).captured(1).toULongLong()
                                 : 8u;
    desc.elementByteSize = static_cast<int>(elemLen);
    desc.elementType = ifxTypeName(2u, elemLen);

    auto it = kIfxDimRe.globalMatch(val);
    while (it.hasNext() && desc.dims.size() < kMaxFortranRank) {
      const auto dm = it.next();
      const int64_t ext = dm.captured(1).toLongLong();
      const int64_t bStride = dm.captured(2).toLongLong();
      const int64_t lb = dm.captured(3).toLongLong();
      desc.dims.append(FortranDescriptorDim{
          lb,
          ext > 0 ? (lb + ext - 1) : (lb - 1),
          elemLen > 0u ? (bStride / static_cast<int64_t>(elemLen)) : 0,
          bStride});
    }
    if (!desc.dims.isEmpty()) {
      desc.rank = static_cast<int>(desc.dims.size());
      desc.valid = true;
      return desc;
    }
  }

  // 2. Standard GDB Fortran array type printout (`real(kind=8) (0:9, -2:5)`).
  const FortranArrayTypeInfo parsed = parseFortranArrayType(typeStr);
  if (!parsed.isFortranArray) return {};

  FortranArrayDescriptor desc;
  desc.valid = true;
  desc.allocated = !val.contains(QStringLiteral("not allocated"), Qt::CaseInsensitive) &&
                   !val.contains(QStringLiteral("not associated"), Qt::CaseInsensitive);
  desc.abi = FortranDescriptorAbi::Unknown;
  desc.rank = static_cast<int>(parsed.dims.size());
  desc.elementType = normalizeElementType(parsed.elementType, &desc.elementByteSize);
  int64_t stride = 1;
  desc.dims.reserve(desc.rank);
  for (const auto& d : parsed.dims) {
    desc.dims.append(FortranDescriptorDim{d.lowerBound, d.upperBound, stride});
    stride *= (std::max)(int64_t{1}, static_cast<int64_t>(d.extent()));
  }
  return desc;
}

FortranSliceSelection FortranArrayDescriptorResolver::resolveSlice(
    const QString& sliceExpr,
    const FortranArrayDescriptor& desc,
    int maxElements) {
  FortranSliceSelection out;
  if (!desc.valid || !desc.allocated || desc.isZeroSized()) return out;
  if (desc.abi != FortranDescriptorAbi::Unknown && desc.baseAddress == 0u) return out;

  const QString trimmed = sliceExpr.trimmed();
  const int openIdx = trimmed.indexOf(QLatin1Char('('));
  const int closeIdx = trimmed.lastIndexOf(QLatin1Char(')'));
  if (openIdx <= 0 || closeIdx <= openIdx) return out;

  out.arrayName = trimmed.left(openIdx).trimmed();
  const QStringList dimExprs = trimmed.mid(openIdx + 1, closeIdx - openIdx - 1)
                                   .split(QLatin1Char(','), Qt::SkipEmptyParts);
  if (dimExprs.size() != desc.dims.size()) return out;

  struct DimRange {
    QVector<int64_t> values;
    bool isScalar = false;
  };
  QVector<DimRange> ranges;
  ranges.reserve(dimExprs.size());

  for (int i = 0; i < dimExprs.size(); ++i) {
    const auto& d = desc.dims[i];
    const QString tok = dimExprs[i].trimmed();
    DimRange r;
    if (!tok.contains(QLatin1Char(':'))) {
      bool ok = false;
      const int64_t idx = tok.toLongLong(&ok);
      if (!ok || idx < d.lowerBound || idx > d.upperBound) return out;
      r.isScalar = true;
      r.values.append(idx);
    } else {
      const QStringList parts = tok.split(QLatin1Char(':'));
      if (parts.size() < 2 || parts.size() > 3) return out;
      bool okLo = true, okHi = true, okStep = true;
      const int64_t lo = parts[0].trimmed().isEmpty() ? d.lowerBound : parts[0].trimmed().toLongLong(&okLo);
      const int64_t hi = parts[1].trimmed().isEmpty() ? d.upperBound : parts[1].trimmed().toLongLong(&okHi);
      const int64_t step = (parts.size() == 3 && !parts[2].trimmed().isEmpty())
                               ? parts[2].trimmed().toLongLong(&okStep)
                               : 1;
      if (!okLo || !okHi || !okStep || step == 0) return out;
      if (lo < d.lowerBound || hi > d.upperBound) return out;
      if (step > 0) {
        for (int64_t v = lo; v <= hi && r.values.size() < maxElements; v += step) r.values.append(v);
      } else {
        for (int64_t v = lo; v >= hi && r.values.size() < maxElements; v += step) r.values.append(v);
      }
      if (r.values.isEmpty()) return out;
    }
    if (!r.isScalar) out.sliceExtents.append(r.values.size());
    ranges.append(std::move(r));
  }

  // Enumerate in Fortran column-major order (dimension 0 varies fastest).
  QVector<int> pos(ranges.size(), 0);
  QVector<int64_t> coords(ranges.size(), 0);
  while (out.linearOffsets.size() < maxElements) {
    QStringList labelParts;
    labelParts.reserve(ranges.size());
    for (int i = 0; i < ranges.size(); ++i) {
      coords[i] = ranges[i].values[pos[i]];
      labelParts << QString::number(coords[i]);
    }
    const auto off = desc.columnMajorElementOffset(coords);
    if (!off.has_value()) return {};
    out.linearOffsets.append(*off);
    out.indexLabels.append(QStringLiteral("(%1)").arg(labelParts.join(QStringLiteral(", "))));

    int carry = 0;
    while (carry < ranges.size()) {
      ++pos[carry];
      if (pos[carry] < ranges[carry].values.size()) break;
      pos[carry] = 0;
      ++carry;
    }
    if (carry == ranges.size()) break;
  }

  out.valid = !out.linearOffsets.isEmpty();
  return out;
}

}  // namespace gridlock::core::hpc
