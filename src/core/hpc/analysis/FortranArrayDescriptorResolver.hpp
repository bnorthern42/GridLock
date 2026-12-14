/// @file FortranArrayDescriptorResolver.hpp
/// @brief Decoder and slice resolver for `gfortran` (`GFC_DESCRIPTOR_TYPE`) and Intel `ifx`/`ifort` (`DopeVector`) Fortran array descriptors.

#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::core::hpc {

/// @brief Compiler ABI family for a decoded Fortran array descriptor.
enum class FortranDescriptorAbi : int {
  Unknown = 0,
  Gfortran = 1,
  IntelIfx = 2,
};

/// @brief Resolved per-dimension bounds and stride metadata for a Fortran array.
struct FortranDescriptorDim {
  int64_t lowerBound = 1;  ///< Inclusive lower bound (may be negative or 0).
  int64_t upperBound = 0;  ///< Inclusive upper bound (`< lowerBound` indicates zero-sized dimension).
  int64_t stride = 1;      ///< Normalized element stride (in elements, column-major).
  int64_t byteStride = 0;  ///< Normalized byte stride (`stride * elementByteSize`).

  [[nodiscard]] int64_t extent() const noexcept {
    return (upperBound >= lowerBound) ? (upperBound - lowerBound + 1) : 0;
  }
};

/// @brief Decoded Fortran allocatable/pointer/assumed-shape array descriptor.
struct FortranArrayDescriptor {
  bool valid = false;
  bool allocated = false;
  FortranDescriptorAbi abi = FortranDescriptorAbi::Unknown;
  int rank = 0;
  uint64_t baseAddress = 0;
  QString elementType;          ///< Normalized Fortran type (`REAL(4)`, `REAL(8)`, `COMPLEX(8)`, `INTEGER(4)`, `INTEGER(8)`, `LOGICAL`).
  int elementByteSize = 0;      ///< Element width in bytes.
  QVector<FortranDescriptorDim> dims;

  /// @brief Returns true when any dimension has `upperBound < lowerBound` (zero-sized array).
  [[nodiscard]] bool isZeroSized() const noexcept;

  /// @brief Returns total element count across all dimensions, or `0` when invalid/unallocated/zero-sized.
  [[nodiscard]] uint64_t totalElements() const noexcept;

  /// @brief Formats dimension bounds as `(l1:u1, l2:u2, ...)`.
  [[nodiscard]] QString boundsSummary() const;

  /// @brief Formats extents as `N1xN2...`.
  [[nodiscard]] QString extentsSummary() const;

  /// @brief Formats a concise human-readable summary for Variables/Diff/Plotter views.
  [[nodiscard]] QString formatSummary() const;

  /// @brief Computes 0-based linear element offset for 1-based / custom-`lbound` Fortran coordinates using column-major strides.
  [[nodiscard]] std::optional<int64_t> columnMajorElementOffset(const QVector<int64_t>& fortranCoords) const noexcept;
};

/// @brief Resolved Fortran array slice specification (e.g., `u(1:10, 5)` or `arr(:, j)`).
struct FortranSliceSelection {
  bool valid = false;
  QString arrayName;
  QVector<int64_t> linearOffsets;    ///< Column-major element offsets relative to `baseAddress`.
  QVector<QString> indexLabels;      ///< Fortran coordinate labels (e.g., `"(1, 5)"`, `"(2, 5)"`).
  QVector<int64_t> sliceExtents;     ///< Resulting extents of non-scalar sliced dimensions.
};

/// @brief Stateless decoder for `gfortran` and Intel `ifx`/`ifort` Fortran array descriptors and slices.
class FortranArrayDescriptorResolver {
 public:
  static constexpr int kMaxFortranRank = 15;

  /// @brief Decodes raw little-endian bytes of a `gfortran` `GFC_DESCRIPTOR_TYPE` (CFI/gfortran v15 layout).
  /// Layout: `base_addr` (+0, 8B), `offset` (+8, 8B), `dtype{elem_len(8B), version(4B), rank(1B), type(1B), attribute(2B)}` (+16, 16B), `span` (+32, 8B), `dim[r]{stride(8B), lbound(8B), ubound(8B)}` (+40 + 24*r).
  [[nodiscard]] static FortranArrayDescriptor decodeGfortranDescriptorBytes(const QByteArray& rawBytes);

  /// @brief Decodes raw little-endian bytes of an Intel `ifx`/`ifort` `DopeVector`.
  /// Layout: `base_addr` (+0, 8B), `elem_len` (+8, 8B), `offset` (+16, 8B), `flags` (+24, 8B; bit 0 = allocated), `rank` (+32, 8B), `type_code` (+40, 8B), `dim[r]{extent(8B), byte_stride(8B), lbound(8B)}` (+48 + 24*r).
  [[nodiscard]] static FortranArrayDescriptor decodeIfxDopeVectorBytes(const QByteArray& rawBytes);

  /// @brief Parses a GDB/MI Fortran variable type + raw value string (either standard GDB Fortran array type like `real(kind=8) (0:9, -2:5)` or a raw `gfortran`/`ifx` descriptor struct printout).
  [[nodiscard]] static FortranArrayDescriptor parseFromGdbOutput(const QString& typeStr,
                                                                 const QString& rawValue);

  /// @brief Resolves a Fortran slice expression (`u(1:10, 5)`, `arr(:, 3)`, `grid(0:4:2, -1)`) against `desc` in column-major order.
  [[nodiscard]] static FortranSliceSelection resolveSlice(const QString& sliceExpr,
                                                          const FortranArrayDescriptor& desc,
                                                          int maxElements = 4096);

  /// @brief Returns a human-readable ABI label (`"gfortran"`, `"ifx"`, or `"unknown"`).
  [[nodiscard]] static QString abiLabel(FortranDescriptorAbi abi);

  /// @brief Normalizes a Fortran element type string (`real(kind=8)` -> `REAL(8)`, `double precision` -> `REAL(8)`, etc.).
  [[nodiscard]] static QString normalizeElementType(const QString& rawType, int* outByteSize = nullptr);
};

}  // namespace gridlock::core::hpc
