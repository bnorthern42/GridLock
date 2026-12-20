#include <QApplication>

int run_sysv_abi_decoder(int argc, char** argv);
int run_source_path_mapper(int argc, char** argv);
int run_debug_step_mode_controller(int argc, char** argv);
int run_stride_security(int argc, char** argv);
int run_sanitizer(int argc, char** argv);
int run_memory_export(int argc, char** argv);
int run_memory_differ(int argc, char** argv);
int run_finalize_wait_detection(int argc, char** argv);
int run_adversarial_parsers(int argc, char** argv);
int run_ompd_hierarchy(int argc, char** argv);
int run_omp_concurrency(int argc, char** argv);
int run_omp_task_affinity(int argc, char** argv);
int run_mpi_communicator_registry(int argc, char** argv);
int run_mpi_datatype_and_collectives(int argc, char** argv);
int run_mpi_rma_and_persistent(int argc, char** argv);
int run_mpi_deterministic_replay(int argc, char** argv);
int run_hybrid_mpi_omp_analyzer(int argc, char** argv);

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  int status = 0;
  status |= run_sysv_abi_decoder(argc, argv);
  status |= run_source_path_mapper(argc, argv);
  status |= run_debug_step_mode_controller(argc, argv);
  status |= run_stride_security(argc, argv);
  status |= run_sanitizer(argc, argv);
  status |= run_memory_export(argc, argv);
  status |= run_memory_differ(argc, argv);
  status |= run_finalize_wait_detection(argc, argv);
  status |= run_adversarial_parsers(argc, argv);
  status |= run_ompd_hierarchy(argc, argv);
  status |= run_omp_concurrency(argc, argv);
  status |= run_omp_task_affinity(argc, argv);
  status |= run_mpi_communicator_registry(argc, argv);
  status |= run_mpi_datatype_and_collectives(argc, argv);
  status |= run_mpi_rma_and_persistent(argc, argv);
  status |= run_mpi_deterministic_replay(argc, argv);
  status |= run_hybrid_mpi_omp_analyzer(argc, argv);
  return status;
}
