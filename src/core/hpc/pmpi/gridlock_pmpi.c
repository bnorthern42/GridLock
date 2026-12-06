/**
 * @file gridlock_pmpi.c
 * @brief Lightweight LD_PRELOAD PMPI shared-memory interposer (`libgridlock_pmpi.so`).
 *
 * Intercepts MPI_Init, MPI_Init_thread, MPI_Isend, MPI_Irecv, MPI_Send, MPI_Recv,
 * MPI_Wait, MPI_Waitall, MPI_Test, and MPI_Finalize via the standard PMPI profiling
 * interface and records active/overwritten/orphaned requests and in-flight messages
 * into a lock-free POSIX shared-memory table (`GridlockPmpiShm.h`) with PIE-safe
 * caller return addresses.
 */

#define _GNU_SOURCE
#include "core/hpc/pmpi/GridlockPmpiShm.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <mpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static gridlock_pmpi_rank_shm_t* g_shm = NULL;
static char g_shm_name[256] = {0};
static int g_host_managed = 0;
static int g_rank = 0;
static int g_world_size = 1;

static void copy_cstr(char* dst, size_t cap, const char* src) {
  if (!dst || cap == 0u) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  size_t n = strlen(src);
  if (n >= cap) n = cap - 1u;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

static void format_comm_label(MPI_Comm comm, char* out, size_t cap) {
  if (comm == MPI_COMM_WORLD) {
    copy_cstr(out, cap, "MPI_COMM_WORLD");
  } else if (comm == MPI_COMM_SELF) {
    copy_cstr(out, cap, "MPI_COMM_SELF");
  } else {
    snprintf(out, cap, "0x%llx", (unsigned long long)(uintptr_t)comm);
  }
}

static uint64_t compute_payload_bytes(int count, MPI_Datatype datatype) {
  if (count <= 0 || datatype == MPI_DATATYPE_NULL) return 0u;
  int dt_size = 0;
  if (PMPI_Type_size(datatype, &dt_size) != MPI_SUCCESS || dt_size <= 0) return 0u;
  return (uint64_t)count * (uint64_t)dt_size;
}

static void init_shm_once(void) {
  if (g_shm != NULL) return;

  int initialized = 0;
  if (PMPI_Initialized(&initialized) == MPI_SUCCESS && initialized) {
    (void)PMPI_Comm_rank(MPI_COMM_WORLD, &g_rank);
    (void)PMPI_Comm_size(MPI_COMM_WORLD, &g_world_size);
  } else {
    const char* env_rank = getenv("GRIDLOCK_PMPI_RANK");
    if (!env_rank) env_rank = getenv("OMPI_COMM_WORLD_RANK");
    if (!env_rank) env_rank = getenv("PMI_RANK");
    if (env_rank && env_rank[0]) g_rank = atoi(env_rank);
  }

  const char* managed = getenv("GRIDLOCK_PMPI_HOST_MANAGED");
  g_host_managed = (managed && strcmp(managed, "1") == 0) ? 1 : 0;

  const char* prefix = getenv("GRIDLOCK_PMPI_SHM_PREFIX");
  if (prefix && prefix[0] == '/') {
    snprintf(g_shm_name, sizeof(g_shm_name), "%s_r%d", prefix, g_rank);
  } else if (prefix && prefix[0] != '\0') {
    snprintf(g_shm_name, sizeof(g_shm_name), "/%s_r%d", prefix, g_rank);
  } else {
    snprintf(g_shm_name, sizeof(g_shm_name), "/gridlock_pmpi_%u_%d_r%d",
             (unsigned)getuid(), (int)getpid(), g_rank);
  }

  const int fd = shm_open(g_shm_name, O_CREAT | O_RDWR, 0600);
  if (fd < 0) return;
  if (ftruncate(fd, (off_t)sizeof(gridlock_pmpi_rank_shm_t)) != 0) {
    close(fd);
    return;
  }
  void* mapped = mmap(NULL, sizeof(gridlock_pmpi_rank_shm_t),
                      PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (mapped == MAP_FAILED) return;

  g_shm = (gridlock_pmpi_rank_shm_t*)mapped;
  memset(g_shm, 0, sizeof(*g_shm));
  const char* host_pid_env = getenv("GRIDLOCK_PMPI_HOST_PID");
  g_shm->host_pid = (host_pid_env && host_pid_env[0]) ? atoi(host_pid_env) : (int32_t)getppid();
  g_shm->rank_pid = (int32_t)getpid();
  g_shm->rank = (int32_t)g_rank;
  g_shm->world_size = (int32_t)g_world_size;
  g_shm->version = GRIDLOCK_PMPI_SHM_VERSION;
  __atomic_store_n(&g_shm->magic, GRIDLOCK_PMPI_SHM_MAGIC, __ATOMIC_RELEASE);
}

static void capture_caller_info(void* ret_addr, uint64_t* out_pc, uint64_t* out_elf_off,
                                char* out_func, size_t func_cap,
                                char* out_mod, size_t mod_cap) {
  uintptr_t pc = (uintptr_t)ret_addr;
  if (pc > 1u) pc -= 1u;
  *out_pc = (uint64_t)pc;
  *out_elf_off = (uint64_t)pc;
  out_func[0] = '\0';
  out_mod[0] = '\0';

  Dl_info dli;
  memset(&dli, 0, sizeof(dli));
  if (pc != 0u && dladdr((const void*)pc, &dli) != 0) {
    if (dli.dli_fbase && pc >= (uintptr_t)dli.dli_fbase) {
      *out_elf_off = (uint64_t)(pc - (uintptr_t)dli.dli_fbase);
    }
    copy_cstr(out_func, func_cap, dli.dli_sname);
    copy_cstr(out_mod, mod_cap, dli.dli_fname);
  }
}

static int record_slot_begin(uint32_t op_kind, int peer, int tag, uint64_t bytes,
                             MPI_Comm comm, uint64_t req_ptr, void* ret_addr) {
  init_shm_once();
  if (!g_shm) return -1;

  __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_ACQ_REL);
  const uint32_t high = g_shm->slot_count;

  /* Detect non-blocking MPI_Request slot overwrite before Wait/Test completion. */
  if (req_ptr != 0u) {
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
      if (g_shm->entries[i].state == GRIDLOCK_PMPI_SLOT_ACTIVE &&
          g_shm->entries[i].request_ptr == req_ptr) {
        g_shm->entries[i].state = GRIDLOCK_PMPI_SLOT_OVERWRITTEN;
      }
    }
  }

  int chosen = -1;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
    if (g_shm->entries[i].state == GRIDLOCK_PMPI_SLOT_EMPTY ||
        g_shm->entries[i].state == GRIDLOCK_PMPI_SLOT_COMPLETED) {
      chosen = (int)i;
      break;
    }
  }
  if (chosen < 0 && high < GRIDLOCK_PMPI_MAX_SLOTS) {
    chosen = (int)high;
    g_shm->slot_count = high + 1u;
  }
  if (chosen >= 0) {
    gridlock_pmpi_slot_t* s = &g_shm->entries[chosen];
    memset(s, 0, sizeof(*s));
    s->op_kind = op_kind;
    s->rank = (int32_t)g_rank;
    s->peer = (int32_t)peer;
    s->tag = (int32_t)tag;
    s->bytes = bytes;
    s->request_ptr = req_ptr;
    format_comm_label(comm, s->comm_utf8, sizeof(s->comm_utf8));
    capture_caller_info(ret_addr, &s->caller_pc, &s->elf_offset,
                        s->func_utf8, sizeof(s->func_utf8),
                        s->module_utf8, sizeof(s->module_utf8));
    __atomic_store_n(&s->state, GRIDLOCK_PMPI_SLOT_ACTIVE, __ATOMIC_RELEASE);
  }
  __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_RELEASE);
  return chosen;
}

static void complete_slot_index(int slot_idx) {
  if (!g_shm || slot_idx < 0 || (uint32_t)slot_idx >= GRIDLOCK_PMPI_MAX_SLOTS) return;
  __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_ACQ_REL);
  if (g_shm->entries[slot_idx].state == GRIDLOCK_PMPI_SLOT_ACTIVE) {
    g_shm->entries[slot_idx].state = GRIDLOCK_PMPI_SLOT_COMPLETED;
  }
  __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_RELEASE);
}

static void complete_request_ptr(uint64_t req_ptr) {
  if (!g_shm || req_ptr == 0u) return;
  __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_ACQ_REL);
  const uint32_t high = g_shm->slot_count;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
    if (g_shm->entries[i].state == GRIDLOCK_PMPI_SLOT_ACTIVE &&
        g_shm->entries[i].request_ptr == req_ptr) {
      g_shm->entries[i].state = GRIDLOCK_PMPI_SLOT_COMPLETED;
    }
  }
  __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_RELEASE);
}

int MPI_Init(int* argc, char*** argv) {
  const int rc = PMPI_Init(argc, argv);
  if (rc == MPI_SUCCESS) init_shm_once();
  return rc;
}

int MPI_Init_thread(int* argc, char*** argv, int required, int* provided) {
  const int rc = PMPI_Init_thread(argc, argv, required, provided);
  if (rc == MPI_SUCCESS) init_shm_once();
  return rc;
}

int MPI_Isend(const void* buf, int count, MPI_Datatype datatype, int dest, int tag,
              MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_ISEND, dest, tag, bytes,
                                     comm, (uint64_t)(uintptr_t)request, ret_addr);
  const int rc = PMPI_Isend(buf, count, datatype, dest, tag, comm, request);
  if (rc != MPI_SUCCESS) complete_slot_index(slot);
  return rc;
}

int MPI_Irecv(void* buf, int count, MPI_Datatype datatype, int source, int tag,
              MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_IRECV, source, tag, bytes,
                                     comm, (uint64_t)(uintptr_t)request, ret_addr);
  const int rc = PMPI_Irecv(buf, count, datatype, source, tag, comm, request);
  if (rc != MPI_SUCCESS) complete_slot_index(slot);
  return rc;
}

int MPI_Send(const void* buf, int count, MPI_Datatype datatype, int dest, int tag,
             MPI_Comm comm) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_SEND, dest, tag, bytes,
                                     comm, 0u, ret_addr);
  const int rc = PMPI_Send(buf, count, datatype, dest, tag, comm);
  complete_slot_index(slot);
  return rc;
}

int MPI_Recv(void* buf, int count, MPI_Datatype datatype, int source, int tag,
             MPI_Comm comm, MPI_Status* status) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_RECV, source, tag, bytes,
                                     comm, 0u, ret_addr);
  const int rc = PMPI_Recv(buf, count, datatype, source, tag, comm, status);
  complete_slot_index(slot);
  return rc;
}

int MPI_Wait(MPI_Request* request, MPI_Status* status) {
  const uint64_t req_ptr = (uint64_t)(uintptr_t)request;
  const int rc = PMPI_Wait(request, status);
  if (rc == MPI_SUCCESS) complete_request_ptr(req_ptr);
  return rc;
}

int MPI_Waitall(int count, MPI_Request array_of_requests[], MPI_Status array_of_statuses[]) {
  const int rc = PMPI_Waitall(count, array_of_requests, array_of_statuses);
  if (rc == MPI_SUCCESS && array_of_requests && count > 0) {
    for (int i = 0; i < count; ++i) {
      complete_request_ptr((uint64_t)(uintptr_t)&array_of_requests[i]);
    }
  }
  return rc;
}

int MPI_Test(MPI_Request* request, int* flag, MPI_Status* status) {
  const uint64_t req_ptr = (uint64_t)(uintptr_t)request;
  const int rc = PMPI_Test(request, flag, status);
  if (rc == MPI_SUCCESS && flag && *flag != 0) complete_request_ptr(req_ptr);
  return rc;
}

int MPI_Finalize(void) {
  if (g_shm) {
    __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_ACQ_REL);
    g_shm->in_finalize = 1u;
    const uint32_t high = g_shm->slot_count;
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
      if (g_shm->entries[i].state == GRIDLOCK_PMPI_SLOT_ACTIVE &&
          g_shm->entries[i].request_ptr != 0u) {
        g_shm->entries[i].state = GRIDLOCK_PMPI_SLOT_ORPHANED_FINALIZE;
      }
    }
    __atomic_fetch_add(&g_shm->seq, 1u, __ATOMIC_RELEASE);
  }
  return PMPI_Finalize();
}

__attribute__((destructor)) static void gridlock_pmpi_fini(void) {
  if (g_shm) {
    munmap(g_shm, sizeof(gridlock_pmpi_rank_shm_t));
    g_shm = NULL;
  }
  if (!g_host_managed && g_shm_name[0] != '\0') {
    shm_unlink(g_shm_name);
  }
}
