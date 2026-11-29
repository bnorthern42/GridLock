/**
 * @file mpi_chaos_target.cpp
 * @brief Multi-rank MPI (and standalone fallback) chaos target for stress-soak testing.
 *
 * Provides deterministic stencil iterations, nested C++ structs and contiguous arrays
 * for live GDB/MI variable-object, memory-read, and ArrayPlotDialog inspection, plus
 * opt-in circular point-to-point deadlock (`--deadlock`) and collective divergence
 * (`--diverge`) modes for exercising DeadlockAnalyzer and mid-flight teardown.
 */

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#ifdef USE_MPI
#include <mpi.h>
#endif

namespace {

struct MeshCell {
  int cell_id = 0;
  double density = 1.0;
  double velocity[3] = {0.0, 0.0, 0.0};
};

struct SolverState {
  int iteration = 0;
  int world_rank = 0;
  int world_size = 1;
  double residual = 0.0;
  MeshCell focus_cell{};
};

void computeStencilStep(SolverState& state, std::vector<double>& field) {
  const std::size_t n = field.size();
  double accum = 0.0;
  for (std::size_t i = 0; i < n; ++i) {
    const double phase = static_cast<double>(state.iteration * 7 + state.world_rank * 3 + static_cast<int>(i));
    field[i] = std::sin(phase * 0.05) + 0.25 * std::cos(phase * 0.11);
    accum += field[i] * field[i];
  }
  state.residual = std::sqrt(accum / static_cast<double>(n > 0 ? n : 1));
  state.focus_cell.cell_id = state.iteration % static_cast<int>(n > 0 ? n : 1);
  state.focus_cell.density = 1.0 + 0.1 * state.residual;
  state.focus_cell.velocity[0] = field.empty() ? 0.0 : field[0];
  state.focus_cell.velocity[1] = field.size() > 1 ? field[1] : 0.0;
  state.focus_cell.velocity[2] = state.residual;
}

}  // namespace

int main(int argc, char** argv) {
  int worldRank = 0;
  int worldSize = 1;

#ifdef USE_MPI
  MPI_Init(&argc, &argv);
  MPI_Comm_rank(MPI_COMM_WORLD, &worldRank);
  MPI_Comm_size(MPI_COMM_WORLD, &worldSize);
#endif

  int maxIters = 60;
  int sleepUs = 2000;
  bool triggerDeadlock = false;
  bool triggerDivergence = false;

  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
      maxIters = std::max(1, std::atoi(argv[++i]));
    } else if (std::strcmp(argv[i], "--sleep-us") == 0 && i + 1 < argc) {
      sleepUs = std::max(0, std::atoi(argv[++i]));
    } else if (std::strcmp(argv[i], "--deadlock") == 0) {
      triggerDeadlock = true;
    } else if (std::strcmp(argv[i], "--diverge") == 0) {
      triggerDivergence = true;
    }
  }

  SolverState state{};
  state.world_rank = worldRank;
  state.world_size = worldSize;
  std::vector<double> field(64, 0.0);

  if (triggerDeadlock) {
#ifdef USE_MPI
    if (worldSize >= 2) {
      double incoming = 0.0;
      const int waitPeer = (worldRank + worldSize - 1) % worldSize;
      MPI_Recv(&incoming, 1, MPI_DOUBLE, waitPeer, 99, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
    } else {
      std::this_thread::sleep_for(std::chrono::seconds(10));
    }
#else
    std::this_thread::sleep_for(std::chrono::seconds(10));
#endif
  }

  if (triggerDivergence) {
#ifdef USE_MPI
    if (worldSize >= 2) {
      if (worldRank == 0) {
        MPI_Barrier(MPI_COMM_WORLD);
      } else {
        double payload = 42.0;
        MPI_Bcast(&payload, 1, MPI_DOUBLE, 0, MPI_COMM_WORLD);
      }
    }
#endif
  }

  for (int iter = 0; iter < maxIters; ++iter) {
    state.iteration = iter;
    computeStencilStep(state, field);
#ifdef USE_MPI
    double globalResidual = 0.0;
    MPI_Allreduce(&state.residual, &globalResidual, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);
    state.residual = globalResidual / static_cast<double>(worldSize);
#endif
    if (sleepUs > 0) {
      std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
    }
  }

#ifdef USE_MPI
  MPI_Finalize();
#endif
  return 0;
}
