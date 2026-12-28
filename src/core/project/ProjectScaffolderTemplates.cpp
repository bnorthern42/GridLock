/**
 * @file ProjectScaffolderTemplates.cpp
 * @brief Starter source-code, CMake/Meson/Makefile, .gitignore, and Slurm batch builders.
 */

#include "ProjectScaffolderTemplates.hpp"

#include "../managers/ConfigManager.hpp"

#include <algorithm>

namespace gridlock::core::detail {

namespace {

QString buildMpiCppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <cstdio>\n"
             "#include <vector>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  MPI_Init(&argc, &argv);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  const double local_contribution = static_cast<double>(rank + 1) * 1.5;\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&local_contribution, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    std::printf(\"[%1] ranks=%d global_sum=%.2f\\n\", world_size, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiCSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <stdio.h>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  MPI_Init(&argc, &argv);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  double local_value = (double)(rank + 1);\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&local_value, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    printf(\"[%1] ranks=%d global_sum=%.2f\\n\", world_size, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiOpenMpCppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <omp.h>\n"
             "#include <cstdio>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  int provided = 0;\n"
             "  MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  double rank_sum = 0.0;\n"
             "  int team_threads = 1;\n"
             "#pragma omp parallel reduction(+ : rank_sum)\n"
             "  {\n"
             "    const int tid = omp_get_thread_num();\n"
             "#pragma omp single\n"
             "    team_threads = omp_get_num_threads();\n"
             "    rank_sum += static_cast<double>((rank + 1) * 10 + tid);\n"
             "  }\n"
             "\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&rank_sum, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    std::printf(\"[%1] ranks=%d threads=%d global_sum=%.1f\\n\", world_size, team_threads, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiOpenMpCSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <omp.h>\n"
             "#include <stdio.h>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  int provided = 0;\n"
             "  MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  double rank_sum = 0.0;\n"
             "  int team_threads = 1;\n"
             "#pragma omp parallel reduction(+ : rank_sum)\n"
             "  {\n"
             "    int tid = omp_get_thread_num();\n"
             "#pragma omp single\n"
             "    team_threads = omp_get_num_threads();\n"
             "    rank_sum += (double)((rank + 1) * 10 + tid);\n"
             "  }\n"
             "\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&rank_sum, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    printf(\"[%1] ranks=%d threads=%d global_sum=%.1f\\n\", world_size, team_threads, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiFortranSource(const QString& targetId) {
  return QStringLiteral(
             "program %1\n"
             "  use iso_fortran_env, only: real64\n"
             "  use mpi\n"
             "  implicit none\n"
             "\n"
             "  integer :: ierr, rank, world_size\n"
             "  real(real64) :: local_val, global_sum\n"
             "\n"
             "  call MPI_Init(ierr)\n"
             "  call MPI_Comm_rank(MPI_COMM_WORLD, rank, ierr)\n"
             "  call MPI_Comm_size(MPI_COMM_WORLD, world_size, ierr)\n"
             "\n"
             "  local_val = real(rank + 1, real64)\n"
             "  global_sum = 0.0_real64\n"
             "  call MPI_Allreduce(local_val, global_sum, 1, MPI_DOUBLE_PRECISION, MPI_SUM, MPI_COMM_WORLD, ierr)\n"
             "\n"
             "  if (rank == 0) then\n"
             "    print '(A,I0,A,F8.2)', '[%1] ranks=', world_size, ' global_sum=', global_sum\n"
             "  end if\n"
             "\n"
             "  call MPI_Finalize(ierr)\n"
             "end program %1\n")
      .arg(targetId);
}

QString buildMpiOpenMpFortranSource(const QString& targetId) {
  return QStringLiteral(
             "program %1\n"
             "  use iso_fortran_env, only: real64\n"
             "  use mpi\n"
             "  use omp_lib\n"
             "  implicit none\n"
             "\n"
             "  integer :: ierr, provided, rank, world_size, tid, team_threads\n"
             "  real(real64) :: rank_sum, global_sum\n"
             "\n"
             "  call MPI_Init_thread(MPI_THREAD_FUNNELED, provided, ierr)\n"
             "  call MPI_Comm_rank(MPI_COMM_WORLD, rank, ierr)\n"
             "  call MPI_Comm_size(MPI_COMM_WORLD, world_size, ierr)\n"
             "\n"
             "  rank_sum = 0.0_real64\n"
             "  team_threads = 1\n"
             "  !$omp parallel private(tid) reduction(+:rank_sum)\n"
             "  tid = omp_get_thread_num()\n"
             "  !$omp single\n"
             "  team_threads = omp_get_num_threads()\n"
             "  !$omp end single\n"
             "  rank_sum = rank_sum + real((rank + 1) * 10 + tid, real64)\n"
             "  !$omp end parallel\n"
             "\n"
             "  global_sum = 0.0_real64\n"
             "  call MPI_Allreduce(rank_sum, global_sum, 1, MPI_DOUBLE_PRECISION, MPI_SUM, MPI_COMM_WORLD, ierr)\n"
             "\n"
             "  if (rank == 0) then\n"
             "    print '(A,I0,A,I0,A,F8.1)', '[%1] ranks=', world_size, ' threads=', team_threads, ' global_sum=', global_sum\n"
             "  end if\n"
             "\n"
             "  call MPI_Finalize(ierr)\n"
             "end program %1\n")
      .arg(targetId);
}

QString buildOpenMpCppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <omp.h>\n"
             "#include <cstdio>\n"
             "#include <vector>\n"
             "\n"
             "int main() {\n"
             "  const std::vector<double> values = {1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5};\n"
             "  double total = 0.0;\n"
             "  int team_threads = 1;\n"
             "#pragma omp parallel for reduction(+ : total)\n"
             "  for (int i = 0; i < static_cast<int>(values.size()); ++i) {\n"
             "    if (i == 0) team_threads = omp_get_num_threads();\n"
             "    total += values[static_cast<std::size_t>(i)];\n"
             "  }\n"
             "  std::printf(\"[%1] threads=%d total=%.2f\\n\", team_threads, total);\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildOpenMpCSource(const QString& targetId) {
  return QStringLiteral(
             "#include <omp.h>\n"
             "#include <stdio.h>\n"
             "\n"
             "int main(void) {\n"
             "  const double values[8] = {1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5};\n"
             "  double total = 0.0;\n"
             "  int team_threads = 1;\n"
             "#pragma omp parallel for reduction(+ : total)\n"
             "  for (int i = 0; i < 8; ++i) {\n"
             "    if (i == 0) team_threads = omp_get_num_threads();\n"
             "    total += values[i];\n"
             "  }\n"
             "  printf(\"[%1] threads=%d total=%.2f\\n\", team_threads, total);\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildOpenMpFortranSource(const QString& targetId) {
  return QStringLiteral(
             "program %1\n"
             "  use iso_fortran_env, only: real64\n"
             "  use omp_lib\n"
             "  implicit none\n"
             "\n"
             "  integer :: i, team_threads\n"
             "  real(real64) :: total\n"
             "\n"
             "  total = 0.0_real64\n"
             "  team_threads = 1\n"
             "  !$omp parallel do reduction(+:total)\n"
             "  do i = 1, 8\n"
             "    if (i == 1) team_threads = omp_get_num_threads()\n"
             "    total = total + real(i, real64) * 1.5_real64\n"
             "  end do\n"
             "  !$omp end parallel do\n"
             "\n"
             "  print '(A,I0,A,F8.2)', '[%1] threads=', team_threads, ' total=', total\n"
             "end program %1\n")
      .arg(targetId);
}

QString buildPthreadsCppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <pthread.h>\n"
             "#include <cstdio>\n"
             "\n"
             "namespace {\n"
             "struct WorkerTask {\n"
             "  int worker_id = 0;\n"
             "  double partial_sum = 0.0;\n"
             "};\n"
             "\n"
             "void* workerEntry(void* raw) {\n"
             "  auto* task = static_cast<WorkerTask*>(raw);\n"
             "  task->partial_sum = static_cast<double>(task->worker_id + 1) * 10.5;\n"
             "  return nullptr;\n"
             "}\n"
             "}  // namespace\n"
             "\n"
             "int main() {\n"
             "  constexpr int kThreads = 4;\n"
             "  pthread_t threads[kThreads]{};\n"
             "  WorkerTask tasks[kThreads]{};\n"
             "  for (int i = 0; i < kThreads; ++i) {\n"
             "    tasks[i].worker_id = i;\n"
             "    pthread_create(&threads[i], nullptr, workerEntry, &tasks[i]);\n"
             "  }\n"
             "  double total = 0.0;\n"
             "  for (int i = 0; i < kThreads; ++i) {\n"
             "    pthread_join(threads[i], nullptr);\n"
             "    total += tasks[i].partial_sum;\n"
             "  }\n"
             "  std::printf(\"[%1] threads=%d total=%.2f\\n\", kThreads, total);\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildPthreadsCSource(const QString& targetId) {
  return QStringLiteral(
             "#include <pthread.h>\n"
             "#include <stdio.h>\n"
             "\n"
             "struct WorkerTask {\n"
             "  int worker_id;\n"
             "  double partial_sum;\n"
             "};\n"
             "\n"
             "static void* worker_entry(void* raw) {\n"
             "  struct WorkerTask* task = (struct WorkerTask*)raw;\n"
             "  task->partial_sum = (double)(task->worker_id + 1) * 10.5;\n"
             "  return NULL;\n"
             "}\n"
             "\n"
             "int main(void) {\n"
             "  enum { kThreads = 4 };\n"
             "  pthread_t threads[kThreads];\n"
             "  struct WorkerTask tasks[kThreads];\n"
             "  for (int i = 0; i < kThreads; ++i) {\n"
             "    tasks[i].worker_id = i;\n"
             "    tasks[i].partial_sum = 0.0;\n"
             "    pthread_create(&threads[i], NULL, worker_entry, &tasks[i]);\n"
             "  }\n"
             "  double total = 0.0;\n"
             "  for (int i = 0; i < kThreads; ++i) {\n"
             "    pthread_join(threads[i], NULL);\n"
             "    total += tasks[i].partial_sum;\n"
             "  }\n"
             "  printf(\"[%1] threads=%d total=%.2f\\n\", kThreads, total);\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildCAppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <stdio.h>\n"
             "\n"
             "int main(void) {\n"
             "  const double values[4] = {1.5, 2.5, 3.5, 4.5};\n"
             "  double total = 0.0;\n"
             "  for (int i = 0; i < 4; ++i) {\n"
             "    total += values[i];\n"
             "  }\n"
             "  printf(\"[%1] count=4 total=%.2f\\n\", total);\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildAsmX86_64Source(const QString& targetId) {
  return QStringLiteral(
             "/*\n"
             " * x86-64 GNU Assembly (GAS) starter for GridLock\n"
             " * Target: %1\n"
             " * Exercises %rax, %rbx, %rcx, and %rdx in a small summation loop\n"
             " * for breakpoints, register inspection, and stepi/nexti debugging.\n"
             " */\n"
             ".section .text\n"
             ".globl main\n"
             ".type main, @function\n"
             "\n"
             "main:\n"
             "    pushq   %rbp\n"
             "    movq    %rsp, %rbp\n"
             "    pushq   %rbx\n"
             "\n"
             "    xorq    %rax, %rax          /* accumulator = 0 */\n"
             "    movq    $1, %rbx            /* current term = 1 */\n"
             "    movq    $10, %rcx           /* loop count = 10 */\n"
             "    xorq    %rdx, %rdx          /* last term added */\n"
             "\n"
             ".Lsum_loop:\n"
             "    addq    %rbx, %rax          /* accumulator += term */\n"
             "    movq    %rbx, %rdx          /* record last term */\n"
             "    incq    %rbx                /* term += 1 */\n"
             "    decq    %rcx                /* count -= 1 */\n"
             "    jnz     .Lsum_loop\n"
             "\n"
             "    /* Expected result: %rax == 55, %rdx == 10. Return 0 on success. */\n"
             "    cmpq    $55, %rax\n"
             "    sete    %al\n"
             "    movzbq  %al, %rax\n"
             "    xorq    $1, %rax\n"
             "\n"
             "    popq    %rbx\n"
             "    popq    %rbp\n"
             "    ret\n"
             ".size main, .-main\n"
             ".section .note.GNU-stack,\"\",@progbits\n")
      .arg(targetId);
}

QString buildAsmArm64Source(const QString& targetId) {
  return QStringLiteral(
             "/*\n"
             " * ARM64 (AArch64) GNU Assembly (GAS) starter for GridLock\n"
             " * Target: %1\n"
             " * Exercises x0-x3 and d0 in a small summation loop for breakpoints,\n"
             " * register inspection, and stepi/nexti debugging.\n"
             " */\n"
             ".section .text\n"
             ".global main\n"
             ".type main, %function\n"
             "\n"
             "main:\n"
             "    stp     x29, x30, [sp, #-16]!\n"
             "    mov     x29, sp\n"
             "\n"
             "    mov     x0, #0                // accumulator = 0\n"
             "    mov     x1, #1                // current term = 1\n"
             "    mov     x2, #10               // loop count = 10\n"
             "    mov     x3, #0                // last term added\n"
             "    fmov    d0, #1.0              // FP register sample\n"
             "\n"
             ".Lsum_loop:\n"
             "    add     x0, x0, x1            // accumulator += term\n"
             "    mov     x3, x1                // record last term\n"
             "    add     x1, x1, #1            // term += 1\n"
             "    subs    x2, x2, #1            // count -= 1\n"
             "    b.ne    .Lsum_loop\n"
             "\n"
             "    // Expected result: x0 == 55, x3 == 10. Return 0 on success.\n"
             "    cmp     x0, #55\n"
             "    cset    w0, ne\n"
             "\n"
             "    ldp     x29, x30, [sp], #16\n"
             "    ret\n"
             ".size main, .-main\n"
             ".section .note.GNU-stack,\"\",@progbits\n")
      .arg(targetId);
}

}  // namespace

QString buildStarterSource(ProjectTemplateId tmpl, const QString& targetId) {
  switch (tmpl) {
    case ProjectTemplateId::MpiCpp: return buildMpiCppSource(targetId);
    case ProjectTemplateId::MpiC: return buildMpiCSource(targetId);
    case ProjectTemplateId::MpiOpenMpCpp: return buildMpiOpenMpCppSource(targetId);
    case ProjectTemplateId::MpiOpenMpC: return buildMpiOpenMpCSource(targetId);
    case ProjectTemplateId::MpiFortran: return buildMpiFortranSource(targetId);
    case ProjectTemplateId::MpiOpenMpFortran: return buildMpiOpenMpFortranSource(targetId);
    case ProjectTemplateId::OpenMpCpp: return buildOpenMpCppSource(targetId);
    case ProjectTemplateId::OpenMpC: return buildOpenMpCSource(targetId);
    case ProjectTemplateId::OpenMpFortran: return buildOpenMpFortranSource(targetId);
    case ProjectTemplateId::PthreadsCpp: return buildPthreadsCppSource(targetId);
    case ProjectTemplateId::PthreadsC: return buildPthreadsCSource(targetId);
    case ProjectTemplateId::CApp: return buildCAppSource(targetId);
    case ProjectTemplateId::AsmX86_64: return buildAsmX86_64Source(targetId);
    case ProjectTemplateId::AsmArm64: return buildAsmArm64Source(targetId);
    case ProjectTemplateId::Cpp23:
    case ProjectTemplateId::FortranFpm:
    case ProjectTemplateId::RustCargo:
    case ProjectTemplateId::OdinApp:
    case ProjectTemplateId::ZigApp: {
      const auto files = buildTemplateSourceFiles(tmpl, BuildSystemKind::CMake, targetId);
      return files.isEmpty() ? QString() : files.first().content;
    }
    case ProjectTemplateId::Custom:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return QString();
  }
  return QString();
}

QString buildCMakeLists(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::AsmX86_64 || tmpl == ProjectTemplateId::AsmArm64) {
    const QString crossHint =
        (tmpl == ProjectTemplateId::AsmArm64)
            ? QStringLiteral(
                  "# For cross-compiling on x86-64, pass:\n"
                  "#   -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_ASM_COMPILER=aarch64-linux-gnu-gcc\n")
            : QString();
    return QStringLiteral(
               "cmake_minimum_required(VERSION 3.20)\n"
               "%3"
               "project(%1 LANGUAGES C ASM)\n\n"
               "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
               "add_executable(%1 %2)\n"
               "target_compile_options(%1 PRIVATE -g)\n"
               "target_link_options(%1 PRIVATE -no-pie)\n")
        .arg(targetId, srcRelPath, crossHint);
  }
  if (tmpl == ProjectTemplateId::MpiC || tmpl == ProjectTemplateId::MpiOpenMpC ||
      tmpl == ProjectTemplateId::OpenMpC || tmpl == ProjectTemplateId::PthreadsC ||
      tmpl == ProjectTemplateId::CApp) {
    const bool usesMpi = (tmpl == ProjectTemplateId::MpiC || tmpl == ProjectTemplateId::MpiOpenMpC);
    const bool usesOmp = (tmpl == ProjectTemplateId::MpiOpenMpC || tmpl == ProjectTemplateId::OpenMpC);
    const bool usesPthreads = (tmpl == ProjectTemplateId::PthreadsC);
    QString findPkgs;
    QStringList links;
    if (usesMpi) {
      findPkgs += QStringLiteral("find_package(MPI REQUIRED)\n");
      links << QStringLiteral("MPI::MPI_C");
    }
    if (usesOmp) {
      findPkgs += QStringLiteral("find_package(OpenMP REQUIRED)\n");
      links << QStringLiteral("OpenMP::OpenMP_C");
    }
    if (usesPthreads) {
      findPkgs += QStringLiteral("find_package(Threads REQUIRED)\n");
      links << QStringLiteral("Threads::Threads");
    }
    const QString findBlock = findPkgs.isEmpty() ? QString() : (findPkgs + QLatin1Char('\n'));
    const QString linkLine = links.isEmpty()
                                 ? QString()
                                 : QStringLiteral("target_link_libraries(%1 PRIVATE %2)\n").arg(targetId, links.join(QLatin1Char(' ')));
    return QStringLiteral(
               "cmake_minimum_required(VERSION 3.20)\n"
               "project(%1 LANGUAGES C)\n\n"
               "set(CMAKE_C_STANDARD 17)\n"
               "set(CMAKE_C_STANDARD_REQUIRED ON)\n"
               "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
               "%3"
               "add_executable(%1 %2)\n"
               "target_compile_options(%1 PRIVATE -g -O0 -Wall -Wextra)\n"
               "%4")
        .arg(targetId, srcRelPath, findBlock, linkLine);
  }
  if (tmpl == ProjectTemplateId::FortranFpm || tmpl == ProjectTemplateId::MpiFortran ||
      tmpl == ProjectTemplateId::MpiOpenMpFortran || tmpl == ProjectTemplateId::OpenMpFortran) {
    const bool usesMpi = (tmpl == ProjectTemplateId::MpiFortran || tmpl == ProjectTemplateId::MpiOpenMpFortran);
    const bool usesOmp = (tmpl == ProjectTemplateId::MpiOpenMpFortran || tmpl == ProjectTemplateId::OpenMpFortran);
    QString findPkgs;
    QStringList links;
    if (usesMpi) {
      findPkgs += QStringLiteral("find_package(MPI REQUIRED)\n");
      links << QStringLiteral("MPI::MPI_Fortran");
    }
    if (usesOmp) {
      findPkgs += QStringLiteral("find_package(OpenMP REQUIRED)\n");
      links << QStringLiteral("OpenMP::OpenMP_Fortran");
    }
    const QString srcs = (tmpl == ProjectTemplateId::FortranFpm)
                             ? QStringLiteral("src/%1.f90 %2").arg(targetId, srcRelPath)
                             : srcRelPath;
    const QString findBlock = findPkgs.isEmpty() ? QString() : (findPkgs + QLatin1Char('\n'));
    const QString linkLine = links.isEmpty()
                                 ? QString()
                                 : QStringLiteral("target_link_libraries(%1 PRIVATE %2)\n").arg(targetId, links.join(QLatin1Char(' ')));
    return QStringLiteral(
               "cmake_minimum_required(VERSION 3.20)\n"
               "project(%1 LANGUAGES Fortran)\n\n"
               "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
               "%3"
               "add_executable(%1 %2)\n"
               "target_compile_options(%1 PRIVATE -g -O0 -Wall -Wextra)\n"
               "%4")
        .arg(targetId, srcs, findBlock, linkLine);
  }
  const bool usesMpi = (tmpl == ProjectTemplateId::MpiCpp || tmpl == ProjectTemplateId::MpiOpenMpCpp);
  const bool usesOmp = (tmpl == ProjectTemplateId::MpiOpenMpCpp || tmpl == ProjectTemplateId::OpenMpCpp);
  const bool usesPthreads = (tmpl == ProjectTemplateId::PthreadsCpp);
  QString findPkgs;
  QStringList links;
  if (usesMpi) {
    findPkgs += QStringLiteral("find_package(MPI REQUIRED)\n");
    links << QStringLiteral("MPI::MPI_CXX");
  }
  if (usesOmp) {
    findPkgs += QStringLiteral("find_package(OpenMP REQUIRED)\n");
    links << QStringLiteral("OpenMP::OpenMP_CXX");
  }
  if (usesPthreads) {
    findPkgs += QStringLiteral("find_package(Threads REQUIRED)\n");
    links << QStringLiteral("Threads::Threads");
  }
  const QString findBlock = findPkgs.isEmpty() ? QString() : (findPkgs + QLatin1Char('\n'));
  const QString linkLine = links.isEmpty()
                               ? QString()
                               : QStringLiteral("target_link_libraries(%1 PRIVATE %2)\n").arg(targetId, links.join(QLatin1Char(' ')));
  return QStringLiteral(
             "cmake_minimum_required(VERSION 3.20)\n"
             "project(%1 LANGUAGES CXX)\n\n"
             "set(CMAKE_CXX_STANDARD 23)\n"
             "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
             "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
             "%3"
             "add_executable(%1 %2)\n"
             "target_compile_options(%1 PRIVATE -g -O0 -Wall -Wextra)\n"
             "%4")
      .arg(targetId, srcRelPath, findBlock, linkLine);
}

QString buildMesonFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::AsmX86_64 || tmpl == ProjectTemplateId::AsmArm64) {
    return QStringLiteral(
               "project('%1', 'c',\n"
               "  default_options : ['optimization=0', 'debug=true'])\n\n"
               "executable('%1', '%2',\n"
               "  c_args : ['-g'],\n"
               "  link_args : ['-no-pie'])\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::MpiC || tmpl == ProjectTemplateId::MpiOpenMpC ||
      tmpl == ProjectTemplateId::OpenMpC || tmpl == ProjectTemplateId::PthreadsC ||
      tmpl == ProjectTemplateId::CApp) {
    const bool usesMpi = (tmpl == ProjectTemplateId::MpiC || tmpl == ProjectTemplateId::MpiOpenMpC);
    const bool usesOmp = (tmpl == ProjectTemplateId::MpiOpenMpC || tmpl == ProjectTemplateId::OpenMpC);
    const bool usesPthreads = (tmpl == ProjectTemplateId::PthreadsC);
    QString decls;
    QStringList deps;
    if (usesMpi) {
      decls += QStringLiteral("mpi_dep = dependency('mpi', language : 'c')\n");
      deps << QStringLiteral("mpi_dep");
    }
    if (usesOmp) {
      decls += QStringLiteral("omp_dep = dependency('openmp')\n");
      deps << QStringLiteral("omp_dep");
    }
    if (usesPthreads) {
      decls += QStringLiteral("threads_dep = dependency('threads')\n");
      deps << QStringLiteral("threads_dep");
    }
    const QString depArg = deps.isEmpty() ? QString()
                                          : QStringLiteral(", dependencies : [%1]").arg(deps.join(QStringLiteral(", ")));
    return QStringLiteral(
               "project('%1', 'c',\n"
               "  default_options : ['c_std=c17', 'optimization=0', 'debug=true', 'warning_level=2'])\n\n"
               "%3executable('%1', '%2'%4)\n")
        .arg(targetId, srcRelPath, decls, depArg);
  }
  if (tmpl == ProjectTemplateId::FortranFpm || tmpl == ProjectTemplateId::MpiFortran ||
      tmpl == ProjectTemplateId::MpiOpenMpFortran || tmpl == ProjectTemplateId::OpenMpFortran) {
    const bool usesMpi = (tmpl == ProjectTemplateId::MpiFortran || tmpl == ProjectTemplateId::MpiOpenMpFortran);
    const bool usesOmp = (tmpl == ProjectTemplateId::MpiOpenMpFortran || tmpl == ProjectTemplateId::OpenMpFortran);
    QString decls;
    QStringList deps;
    if (usesMpi) {
      decls += QStringLiteral("mpi_dep = dependency('mpi', language : 'fortran')\n");
      deps << QStringLiteral("mpi_dep");
    }
    if (usesOmp) {
      decls += QStringLiteral("omp_dep = dependency('openmp', language : 'fortran')\n");
      deps << QStringLiteral("omp_dep");
    }
    const QString srcs = (tmpl == ProjectTemplateId::FortranFpm)
                             ? QStringLiteral("['src/%1.f90', '%2']").arg(targetId, srcRelPath)
                             : QStringLiteral("'%1'").arg(srcRelPath);
    const QString depArg = deps.isEmpty() ? QString()
                                          : QStringLiteral(", dependencies : [%1]").arg(deps.join(QStringLiteral(", ")));
    return QStringLiteral(
               "project('%1', 'fortran',\n"
               "  default_options : ['optimization=0', 'debug=true', 'warning_level=2'])\n\n"
               "%3executable('%1', %2%4)\n")
        .arg(targetId, srcs, decls, depArg);
  }
  const bool usesMpi = (tmpl == ProjectTemplateId::MpiCpp || tmpl == ProjectTemplateId::MpiOpenMpCpp);
  const bool usesOmp = (tmpl == ProjectTemplateId::MpiOpenMpCpp || tmpl == ProjectTemplateId::OpenMpCpp);
  const bool usesPthreads = (tmpl == ProjectTemplateId::PthreadsCpp);
  QString decls;
  QStringList deps;
  if (usesMpi) {
    decls += QStringLiteral("mpi_dep = dependency('mpi', language : 'cpp')\n");
    deps << QStringLiteral("mpi_dep");
  }
  if (usesOmp) {
    decls += QStringLiteral("omp_dep = dependency('openmp')\n");
    deps << QStringLiteral("omp_dep");
  }
  if (usesPthreads) {
    decls += QStringLiteral("threads_dep = dependency('threads')\n");
    deps << QStringLiteral("threads_dep");
  }
  const QString depArg = deps.isEmpty() ? QString()
                                        : QStringLiteral(", dependencies : [%1]").arg(deps.join(QStringLiteral(", ")));
  return QStringLiteral(
             "project('%1', 'cpp',\n"
             "  default_options : ['cpp_std=c++23', 'optimization=0', 'debug=true', 'warning_level=2'])\n\n"
             "%3executable('%1', '%2'%4)\n")
      .arg(targetId, srcRelPath, decls, depArg);
}

QString buildMakefile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::AsmX86_64) {
    return QStringLiteral(
               "CC ?= gcc\n"
               "ASFLAGS ?= -g -no-pie\n"
               "TARGET := build/%1\n\n"
               "all: $(TARGET)\n\n"
               "$(TARGET): %2\n"
               "\t@mkdir -p build\n"
               "\t$(CC) $(ASFLAGS) $< -o $@\n\n"
               "clean:\n"
               "\trm -rf build\n\n"
               ".PHONY: all clean\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::AsmArm64) {
    return QStringLiteral(
               "# Override CROSS_COMPILE (e.g., CROSS_COMPILE=aarch64-linux-gnu-) when building on x86-64.\n"
               "CROSS_COMPILE ?=\n"
               "CC ?= $(CROSS_COMPILE)gcc\n"
               "ASFLAGS ?= -g -no-pie\n"
               "TARGET := build/%1\n\n"
               "all: $(TARGET)\n\n"
               "$(TARGET): %2\n"
               "\t@mkdir -p build\n"
               "\t$(CC) $(ASFLAGS) $< -o $@\n\n"
               "clean:\n"
               "\trm -rf build\n\n"
               ".PHONY: all clean\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::MpiC || tmpl == ProjectTemplateId::MpiOpenMpC ||
      tmpl == ProjectTemplateId::OpenMpC || tmpl == ProjectTemplateId::PthreadsC ||
      tmpl == ProjectTemplateId::CApp) {
    const QString cc = (tmpl == ProjectTemplateId::MpiC || tmpl == ProjectTemplateId::MpiOpenMpC)
                           ? QStringLiteral("mpicc")
                           : QStringLiteral("gcc");
    QString extraFlags;
    if (tmpl == ProjectTemplateId::MpiOpenMpC || tmpl == ProjectTemplateId::OpenMpC) extraFlags += QStringLiteral(" -fopenmp");
    if (tmpl == ProjectTemplateId::PthreadsC) extraFlags += QStringLiteral(" -pthread");
    return QStringLiteral(
               "CC ?= %3\n"
               "CFLAGS ?= -std=c17%4 -g -O0 -Wall -Wextra\n"
               "TARGET := build/%1\n\n"
               "all: $(TARGET)\n\n"
               "$(TARGET): %2\n"
               "\t@mkdir -p build\n"
               "\t$(CC) $(CFLAGS) $< -o $@\n\n"
               "clean:\n"
               "\trm -rf build\n\n"
               ".PHONY: all clean\n")
        .arg(targetId, srcRelPath, cc, extraFlags);
  }
  if (tmpl == ProjectTemplateId::FortranFpm || tmpl == ProjectTemplateId::MpiFortran ||
      tmpl == ProjectTemplateId::MpiOpenMpFortran || tmpl == ProjectTemplateId::OpenMpFortran) {
    const QString fc = (tmpl == ProjectTemplateId::MpiFortran || tmpl == ProjectTemplateId::MpiOpenMpFortran)
                           ? QStringLiteral("mpifort")
                           : QStringLiteral("gfortran");
    const QString ompFlag = (tmpl == ProjectTemplateId::MpiOpenMpFortran || tmpl == ProjectTemplateId::OpenMpFortran)
                                ? QStringLiteral(" -fopenmp")
                                : QString();
    const QString deps = (tmpl == ProjectTemplateId::FortranFpm)
                             ? QStringLiteral("src/%1.f90 %2").arg(targetId, srcRelPath)
                             : srcRelPath;
    const QString compileArgs = (tmpl == ProjectTemplateId::FortranFpm)
                                    ? QStringLiteral("-Jbuild $^")
                                    : QStringLiteral("$<");
    return QStringLiteral(
               "FC ?= %3\n"
               "FFLAGS ?=%4 -g -O0 -Wall -Wextra\n"
               "TARGET := build/%1\n\n"
               "all: $(TARGET)\n\n"
               "$(TARGET): %2\n"
               "\t@mkdir -p build\n"
               "\t$(FC) $(FFLAGS) %5 -o $@\n\n"
               "clean:\n"
               "\trm -rf build *.mod\n\n"
               ".PHONY: all clean\n")
        .arg(targetId, deps, fc, ompFlag, compileArgs);
  }
  const QString cxx = (tmpl == ProjectTemplateId::MpiCpp || tmpl == ProjectTemplateId::MpiOpenMpCpp)
                          ? QStringLiteral("mpicxx")
                          : QStringLiteral("g++");
  QString extraFlags;
  if (tmpl == ProjectTemplateId::MpiOpenMpCpp || tmpl == ProjectTemplateId::OpenMpCpp) extraFlags += QStringLiteral(" -fopenmp");
  if (tmpl == ProjectTemplateId::PthreadsCpp) extraFlags += QStringLiteral(" -pthread");
  return QStringLiteral(
             "CXX ?= %3\n"
             "CXXFLAGS ?= -std=c++23%4 -g -O0 -Wall -Wextra\n"
             "TARGET := build/%1\n\n"
             "all: $(TARGET)\n\n"
             "$(TARGET): %2\n"
             "\t@mkdir -p build\n"
             "\t$(CXX) $(CXXFLAGS) $< -o $@\n\n"
             "clean:\n"
             "\trm -rf build\n\n"
             ".PHONY: all clean\n")
      .arg(targetId, srcRelPath, cxx, extraFlags);
}

QString buildGitIgnore(ProjectTemplateId tmpl) {
  QString out = QStringLiteral(
      "build/\n"
      "builddir/\n"
      "build_*/\n"
      "bazel-*\n"
      ".xmake/\n"
      "compile_commands.json\n"
      "*.o\n"
      "*.mod\n"
      "gridlock_*.log\n"
      ".gridlock/sessions/\n");
  if (tmpl == ProjectTemplateId::RustCargo) out += QStringLiteral("target/\n");
  if (tmpl == ProjectTemplateId::ZigApp) out += QStringLiteral("zig-out/\n.zig-cache/\nzig-cache/\n");
  return out;
}

QString buildSlurmBatchScript(const ProjectScaffoldSpec& spec, const QString& relOrAbsTarget) {
  const SlurmSettings sl = ConfigManager::instance().slurmSettings();
  const QString jobName = ProjectScaffolder::sanitizeTargetIdentifier(spec.projectName);
  const bool usesMpi = ProjectScaffolder::templateUsesMpi(spec.templateId);
  const int ranks = usesMpi ? (std::max)(1, spec.mpiRanks) : 1;
  const QString partition = sl.partition.trimmed().isEmpty() ? QStringLiteral("batch") : sl.partition.trimmed();
  const QString wallTime = sl.wallTime.trimmed().isEmpty() ? QStringLiteral("00:30:00") : sl.wallTime.trimmed();
  const QString argsSuffix = spec.targetArguments.trimmed().isEmpty()
                                 ? QString()
                                 : (QLatin1Char(' ') + spec.targetArguments.trimmed());
  const QString runLine = usesMpi
                              ? QStringLiteral("srun -n %1 %2%3\n").arg(QString::number(ranks), relOrAbsTarget, argsSuffix)
                              : QStringLiteral("%1%2\n").arg(relOrAbsTarget, argsSuffix);
  return QStringLiteral(
             "#!/bin/bash\n"
             "#SBATCH --job-name=%1\n"
             "#SBATCH --partition=%2\n"
             "#SBATCH --ntasks=%3\n"
             "#SBATCH --time=%4\n"
             "#SBATCH --output=gridlock_%j.log\n\n"
             "%5")
      .arg(jobName, partition, QString::number(ranks), wallTime, runLine);
}

QString primarySourceRelativePath(ProjectTemplateId tmpl) {
  switch (tmpl) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiOpenMpCpp:
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::PthreadsCpp:
    case ProjectTemplateId::Cpp23:
      return QStringLiteral("src/main.cpp");
    case ProjectTemplateId::MpiC:
    case ProjectTemplateId::MpiOpenMpC:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::PthreadsC:
    case ProjectTemplateId::CApp:
      return QStringLiteral("src/main.c");
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
    case ProjectTemplateId::OpenMpFortran:
      return QStringLiteral("src/main.f90");
    case ProjectTemplateId::FortranFpm:
      return QStringLiteral("app/main.f90");
    case ProjectTemplateId::RustCargo:
      return QStringLiteral("src/main.rs");
    case ProjectTemplateId::OdinApp:
      return QStringLiteral("src/main.odin");
    case ProjectTemplateId::ZigApp:
      return QStringLiteral("src/main.zig");
    case ProjectTemplateId::AsmX86_64:
    case ProjectTemplateId::AsmArm64:
      return QStringLiteral("src/main.s");
    case ProjectTemplateId::Custom:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return QString();
  }
  return QString();
}

int starterBreakpointLine(ProjectTemplateId tmpl) {
  switch (tmpl) {
    case ProjectTemplateId::MpiCpp: return 14;
    case ProjectTemplateId::MpiC: return 13;
    case ProjectTemplateId::MpiOpenMpCpp: return 24;
    case ProjectTemplateId::MpiOpenMpC: return 25;
    case ProjectTemplateId::MpiFortran: return 15;
    case ProjectTemplateId::MpiOpenMpFortran: return 25;
    case ProjectTemplateId::OpenMpCpp: return 12;
    case ProjectTemplateId::OpenMpC: return 11;
    case ProjectTemplateId::OpenMpFortran: return 14;
    case ProjectTemplateId::PthreadsCpp: return 28;
    case ProjectTemplateId::PthreadsC: return 27;
    case ProjectTemplateId::Cpp23: return 7;
    case ProjectTemplateId::CApp: return 7;
    case ProjectTemplateId::FortranFpm: return 8;
    case ProjectTemplateId::RustCargo: return 7;
    case ProjectTemplateId::OdinApp: return 15;
    case ProjectTemplateId::ZigApp: return 13;
    case ProjectTemplateId::AsmX86_64: return 16;
    case ProjectTemplateId::AsmArm64: return 15;
    case ProjectTemplateId::Custom:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return 0;
  }
  return 0;
}

}  // namespace gridlock::core::detail
