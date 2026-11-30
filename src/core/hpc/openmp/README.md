# OpenMP OMPD Inspector (`src/core/hpc/openmp/`)

RAII-managed `libompd.so` dynamic loader and graceful GDB/LLDB fallback engine (`OmpdInspector`) that inspects OpenMP logical parallel regions, teams, `omp_get_thread_num()` thread mappings, barrier/reduction wait states, `omp task` creation backtraces, and runtime frame collapsing (`GOMP_*`, `__kmp_*`, `ompc_*`).
