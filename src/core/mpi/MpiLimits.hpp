/// @file MpiLimits.hpp
/// @brief Single source of truth for GridLock's single-host MPI rank capacity (`kMaxMpiRanks = 256`).

#pragma once

#include "core/hpc/pmpi/GridlockPmpiShm.h"

namespace gridlock::core::mpi {

/// @brief Unified single-host maximum MPI rank count enforced across UI controls,
///        analyzers, registries, replay traces, and the PMPI shared-memory ring buffer.
inline constexpr int kMaxMpiRanks = 256;

static_assert(kMaxMpiRanks == static_cast<int>(GRIDLOCK_PMPI_MAX_WORLD_RANKS),
              "kMaxMpiRanks must match GRIDLOCK_PMPI_MAX_WORLD_RANKS in GridlockPmpiShm.h");

}  // namespace gridlock::core::mpi
