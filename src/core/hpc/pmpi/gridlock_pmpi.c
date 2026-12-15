/**
 * @file gridlock_pmpi.c
 * @brief Thread-safe LD_PRELOAD PMPI shared-memory interposer (`libgridlock_pmpi.so`).
 *
 * Intercepts MPI_Init, MPI_Init_thread, communicator creation/free, point-to-point
 * send/recv/request operations, MPI_Wait/Waitall/Test, and MPI_Finalize via PMPI,
 * recording active queues, bounded payload previews, and communicator topologies into
 * a per-rank POSIX shared-memory segment (`GridlockPmpiShm.h`).
 */

#define _GNU_SOURCE
#include "core/hpc/pmpi/gridlock_pmpi_internal.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int g_gridlock_pmpi_rank = 0;

static gridlock_pmpi_rank_shm_t* g_shm = NULL;
static GRIDLOCK_SHM_ALIGNAS(64) pthread_mutex_t g_pmpi_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_shm_once = PTHREAD_ONCE_INIT;
static char g_shm_name[256] = {0};
static int g_host_managed = 0;
static int g_world_size = 1;

gridlock_pmpi_rank_shm_t* gridlock_pmpi_get_shm(void) {
  return __atomic_load_n(&g_shm, __ATOMIC_ACQUIRE);
}

void gridlock_pmpi_lock(void) {
  (void)pthread_mutex_lock(&g_pmpi_mu);
}

void gridlock_pmpi_unlock(void) {
  (void)pthread_mutex_unlock(&g_pmpi_mu);
}

void gridlock_pmpi_copy_cstr(char* dst, size_t cap, const char* src) {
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

void gridlock_pmpi_format_comm_label_locked(MPI_Comm comm, char* out, size_t cap) {
  if (comm == MPI_COMM_WORLD) {
    gridlock_pmpi_copy_cstr(out, cap, "MPI_COMM_WORLD");
    return;
  }
  if (comm == MPI_COMM_SELF) {
    gridlock_pmpi_copy_cstr(out, cap, "MPI_COMM_SELF");
    return;
  }
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm != NULL) {
    const uint64_t handle = (uint64_t)(uintptr_t)comm;
    const uint32_t limit = shm->comm_count < GRIDLOCK_PMPI_MAX_COMMS
                               ? shm->comm_count
                               : GRIDLOCK_PMPI_MAX_COMMS;
    for (uint32_t i = 0u; i < limit; ++i) {
      if (shm->comms[i].active &&
          shm->comms[i].comm_handle == handle &&
          shm->comms[i].label_utf8[0] != '\0') {
        gridlock_pmpi_copy_cstr(out, cap, shm->comms[i].label_utf8);
        return;
      }
    }
  }
  snprintf(out, cap, "0x%llx", (unsigned long long)(uintptr_t)comm);
}

static void record_comm_create(MPI_Comm newcomm, MPI_Comm parent_comm, uint32_t op_kind,
                               int color, int key, int cart_ndims,
                               const int* cart_dims, const int* cart_periods) {
  if (newcomm == MPI_COMM_NULL) return;
  gridlock_pmpi_init_shm_once();
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm) return;

  int sub_rank = -1;
  int sub_size = 0;
  if (PMPI_Comm_rank(newcomm, &sub_rank) != MPI_SUCCESS ||
      PMPI_Comm_size(newcomm, &sub_size) != MPI_SUCCESS || sub_size <= 0) {
    return;
  }
  if (sub_size > (int)GRIDLOCK_PMPI_MAX_WORLD_RANKS) {
    sub_size = (int)GRIDLOCK_PMPI_MAX_WORLD_RANKS;
  }

  int world_ranks[GRIDLOCK_PMPI_MAX_WORLD_RANKS];
  for (int i = 0; i < sub_size; ++i) world_ranks[i] = -1;
  if (newcomm == MPI_COMM_WORLD) {
    for (int i = 0; i < sub_size; ++i) world_ranks[i] = i;
  } else {
    MPI_Group world_grp = MPI_GROUP_NULL;
    MPI_Group sub_grp = MPI_GROUP_NULL;
    if (PMPI_Comm_group(MPI_COMM_WORLD, &world_grp) == MPI_SUCCESS &&
        PMPI_Comm_group(newcomm, &sub_grp) == MPI_SUCCESS) {
      int sub_indices[GRIDLOCK_PMPI_MAX_WORLD_RANKS];
      for (int i = 0; i < sub_size; ++i) sub_indices[i] = i;
      (void)PMPI_Group_translate_ranks(sub_grp, sub_size, sub_indices, world_grp, world_ranks);
    }
    if (sub_grp != MPI_GROUP_NULL) (void)PMPI_Group_free(&sub_grp);
    if (world_grp != MPI_GROUP_NULL) (void)PMPI_Group_free(&world_grp);
  }

  int clamped_ndims = 0;
  int dims_buf[GRIDLOCK_PMPI_MAX_CART_DIMS] = {0, 0, 0};
  int periods_buf[GRIDLOCK_PMPI_MAX_CART_DIMS] = {0, 0, 0};
  int coords_buf[GRIDLOCK_PMPI_MAX_CART_DIMS] = {0, 0, 0};
  if (op_kind == GRIDLOCK_PMPI_COMM_CART && cart_ndims > 0) {
    clamped_ndims = cart_ndims <= (int)GRIDLOCK_PMPI_MAX_CART_DIMS
                        ? cart_ndims
                        : (int)GRIDLOCK_PMPI_MAX_CART_DIMS;
    int topo_type = MPI_UNDEFINED;
    if (PMPI_Topo_test(newcomm, &topo_type) == MPI_SUCCESS && topo_type == MPI_CART &&
        cart_ndims <= (int)GRIDLOCK_PMPI_MAX_CART_DIMS) {
      (void)PMPI_Cart_get(newcomm, clamped_ndims, dims_buf, periods_buf, coords_buf);
    } else if (cart_dims && cart_periods) {
      for (int d = 0; d < clamped_ndims; ++d) {
        dims_buf[d] = cart_dims[d];
        periods_buf[d] = cart_periods[d] ? 1 : 0;
      }
    }
  }

  const uint64_t handle = (uint64_t)(uintptr_t)newcomm;
  const uint64_t parent_h = (parent_comm != MPI_COMM_NULL) ? (uint64_t)(uintptr_t)parent_comm : 0u;

  gridlock_pmpi_lock();
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  const uint32_t high = shm->comm_count;
  int chosen = -1;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_COMMS; ++i) {
    if (shm->comms[i].active && shm->comms[i].comm_handle == handle) {
      chosen = (int)i;
      break;
    }
  }
  if (chosen < 0) {
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_COMMS; ++i) {
      if (!shm->comms[i].active) {
        chosen = (int)i;
        break;
      }
    }
  }
  if (chosen < 0 && high < GRIDLOCK_PMPI_MAX_COMMS) {
    chosen = (int)high;
    shm->comm_count = high + 1u;
  }

  if (chosen >= 0) {
    gridlock_pmpi_comm_entry_t* c = &shm->comms[chosen];
    memset(c, 0, sizeof(*c));
    c->op_kind = op_kind;
    c->comm_handle = handle;
    c->parent_handle = parent_h;
    c->local_rank = (int32_t)sub_rank;
    c->comm_size = (int32_t)sub_size;
    c->color = (int32_t)color;
    c->key = (int32_t)key;
    c->cart_ndims = (int32_t)clamped_ndims;
    for (int d = 0; d < clamped_ndims; ++d) {
      c->cart_dims[d] = (int32_t)dims_buf[d];
      c->cart_periods[d] = (int32_t)periods_buf[d];
      c->cart_coords[d] = (int32_t)coords_buf[d];
    }
    for (int i = 0; i < sub_size; ++i) {
      c->world_ranks[i] = (int32_t)world_ranks[i];
    }
    if (op_kind == GRIDLOCK_PMPI_COMM_WORLD) {
      gridlock_pmpi_copy_cstr(c->label_utf8, sizeof(c->label_utf8), "MPI_COMM_WORLD");
    } else if (op_kind == GRIDLOCK_PMPI_COMM_SPLIT) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "Split[c=%d]", color);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_SPLIT_TYPE) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "SplitType[%d]", color);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_CREATE) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "CommCreate[%d]", sub_size);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_CREATE_GRP) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "CommCreateGroup[%d]", sub_size);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_DUP) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "CommDup[%d]", sub_size);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_CART && clamped_ndims == 2) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "Cart %dx%d", dims_buf[0], dims_buf[1]);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_CART && clamped_ndims == 3) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "Cart %dx%dx%d", dims_buf[0], dims_buf[1], dims_buf[2]);
    } else if (op_kind == GRIDLOCK_PMPI_COMM_CART && clamped_ndims == 1) {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "Cart %dD", dims_buf[0]);
    } else {
      snprintf(c->label_utf8, sizeof(c->label_utf8), "Comm[0x%llx]", (unsigned long long)handle);
    }
    __atomic_store_n(&c->active, 1u, __ATOMIC_RELEASE);
  }
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

static void record_comm_free(MPI_Comm comm) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || comm == MPI_COMM_NULL || comm == MPI_COMM_WORLD || comm == MPI_COMM_SELF) return;
  const uint64_t handle = (uint64_t)(uintptr_t)comm;
  gridlock_pmpi_lock();
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  const uint32_t high = shm->comm_count;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_COMMS; ++i) {
    if (shm->comms[i].active && shm->comms[i].comm_handle == handle) {
      __atomic_store_n(&shm->comms[i].active, 0u, __ATOMIC_RELEASE);
    }
  }
  gridlock_pmpi_reset_comm_coll_seq_locked(handle);
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

uint64_t gridlock_pmpi_compute_payload_bytes(int count, MPI_Datatype datatype) {
  if (count <= 0 || datatype == MPI_DATATYPE_NULL) return 0u;
  int dt_size = 0;
  if (PMPI_Type_size(datatype, &dt_size) != MPI_SUCCESS || dt_size <= 0) return 0u;
  return (uint64_t)count * (uint64_t)dt_size;
}

static void init_shm_impl(void) {
  int initialized = 0;
  if (PMPI_Initialized(&initialized) == MPI_SUCCESS && initialized) {
    (void)PMPI_Comm_rank(MPI_COMM_WORLD, &g_gridlock_pmpi_rank);
    (void)PMPI_Comm_size(MPI_COMM_WORLD, &g_world_size);
  } else {
    const char* env_rank = getenv("GRIDLOCK_PMPI_RANK");
    if (!env_rank) env_rank = getenv("OMPI_COMM_WORLD_RANK");
    if (!env_rank) env_rank = getenv("PMI_RANK");
    if (env_rank && env_rank[0]) g_gridlock_pmpi_rank = atoi(env_rank);
  }

  const char* managed = getenv("GRIDLOCK_PMPI_HOST_MANAGED");
  g_host_managed = (managed && strcmp(managed, "1") == 0) ? 1 : 0;

  const char* prefix = getenv("GRIDLOCK_PMPI_SHM_PREFIX");
  if (prefix && prefix[0] == '/') {
    snprintf(g_shm_name, sizeof(g_shm_name), "%s_r%d", prefix, g_gridlock_pmpi_rank);
  } else if (prefix && prefix[0] != '\0') {
    snprintf(g_shm_name, sizeof(g_shm_name), "/%s_r%d", prefix, g_gridlock_pmpi_rank);
  } else {
    snprintf(g_shm_name, sizeof(g_shm_name), "/gridlock_pmpi_%u_%d_r%d",
             (unsigned)getuid(), (int)getpid(), g_gridlock_pmpi_rank);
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

  gridlock_pmpi_rank_shm_t* local = (gridlock_pmpi_rank_shm_t*)mapped;
  memset(local, 0, sizeof(*local));
  const char* host_pid_env = getenv("GRIDLOCK_PMPI_HOST_PID");
  local->host_pid =
      (host_pid_env && host_pid_env[0]) ? atoi(host_pid_env) : (int32_t)getppid();
  local->rank_pid = (int32_t)getpid();
  local->rank = (int32_t)g_gridlock_pmpi_rank;
  local->world_size = (int32_t)g_world_size;
  local->version = GRIDLOCK_PMPI_SHM_VERSION;
  __atomic_store_n(&local->magic, GRIDLOCK_PMPI_SHM_MAGIC, __ATOMIC_RELEASE);
  __atomic_store_n(&g_shm, local, __ATOMIC_RELEASE);
}

void gridlock_pmpi_init_shm_once(void) {
  (void)pthread_once(&g_shm_once, init_shm_impl);
}

void gridlock_pmpi_capture_caller_info(void* ret_addr, uint64_t* out_pc, uint64_t* out_elf_off,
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
    gridlock_pmpi_copy_cstr(out_func, func_cap, dli.dli_sname);
    gridlock_pmpi_copy_cstr(out_mod, mod_cap, dli.dli_fname);
  }
}

static int record_slot_begin(uint32_t op_kind, int peer, int tag, uint64_t bytes,
                             const void* buf, int count, MPI_Datatype datatype,
                             MPI_Comm comm, uint64_t req_ptr, void* ret_addr) {
  gridlock_pmpi_init_shm_once();
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm) return -1;

  /* Perform dynamic loader & MPI_Type queries completely outside lock and seqlock. */
  uint64_t caller_pc = 0u;
  uint64_t elf_offset = 0u;
  char func_buf[64] = {0};
  char mod_buf[192] = {0};
  gridlock_pmpi_capture_caller_info(ret_addr, &caller_pc, &elf_offset,
                                    func_buf, sizeof(func_buf), mod_buf, sizeof(mod_buf));

  uint8_t local_preview[GRIDLOCK_PMPI_PREVIEW_BYTES] = {0};
  uint32_t preview_len = 0u;
  if (op_kind == GRIDLOCK_PMPI_OP_ISEND || op_kind == GRIDLOCK_PMPI_OP_SEND) {
    preview_len = gridlock_pmpi_capture_preview_bytes(buf, count, datatype,
                                                      local_preview, sizeof(local_preview));
  }

  gridlock_pmpi_lock();
  char dtype_sig[48] = {0};
  char comm_buf[32] = {0};
  (void)gridlock_pmpi_format_dtype_signature_locked(datatype, dtype_sig, sizeof(dtype_sig));
  gridlock_pmpi_format_comm_label_locked(comm, comm_buf, sizeof(comm_buf));

  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  const uint32_t high = shm->slot_count;

  if (req_ptr != 0u) {
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
      if (shm->entries[i].state == GRIDLOCK_PMPI_SLOT_ACTIVE &&
          shm->entries[i].request_ptr == req_ptr) {
        shm->entries[i].state = GRIDLOCK_PMPI_SLOT_OVERWRITTEN;
      }
    }
  }

  int chosen = -1;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
    if (shm->entries[i].state == GRIDLOCK_PMPI_SLOT_EMPTY ||
        shm->entries[i].state == GRIDLOCK_PMPI_SLOT_COMPLETED) {
      chosen = (int)i;
      break;
    }
  }
  if (chosen < 0 && high < GRIDLOCK_PMPI_MAX_SLOTS) {
    chosen = (int)high;
    shm->slot_count = high + 1u;
  }
  if (chosen >= 0) {
    gridlock_pmpi_slot_t* s = &shm->entries[chosen];
    memset(s, 0, sizeof(*s));
    s->op_kind = op_kind;
    s->rank = (int32_t)g_gridlock_pmpi_rank;
    s->peer = (int32_t)peer;
    s->tag = (int32_t)tag;
    s->bytes = bytes;
    s->request_ptr = req_ptr;
    s->caller_pc = caller_pc;
    s->elf_offset = elf_offset;
    s->datatype_handle = (uint64_t)(uintptr_t)datatype;
    s->elem_count = (int32_t)count;
    s->preview_len = preview_len;
    gridlock_pmpi_copy_cstr(s->comm_utf8, sizeof(s->comm_utf8), comm_buf);
    gridlock_pmpi_copy_cstr(s->func_utf8, sizeof(s->func_utf8), func_buf);
    gridlock_pmpi_copy_cstr(s->module_utf8, sizeof(s->module_utf8), mod_buf);
    gridlock_pmpi_copy_cstr(s->datatype_sig_utf8, sizeof(s->datatype_sig_utf8), dtype_sig);
    if (preview_len > 0u) {
      memcpy(s->preview_bytes, local_preview, preview_len);
    }
    __atomic_store_n(&s->state, GRIDLOCK_PMPI_SLOT_ACTIVE, __ATOMIC_RELEASE);
  }
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
  return chosen;
}

static void complete_slot_index(int slot_idx) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || slot_idx < 0 || (uint32_t)slot_idx >= GRIDLOCK_PMPI_MAX_SLOTS) return;
  gridlock_pmpi_lock();
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  if (shm->entries[slot_idx].state == GRIDLOCK_PMPI_SLOT_ACTIVE) {
    shm->entries[slot_idx].state = GRIDLOCK_PMPI_SLOT_COMPLETED;
  }
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

void gridlock_pmpi_complete_request_ptr(uint64_t req_ptr) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || req_ptr == 0u) return;
  gridlock_pmpi_lock();
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  const uint32_t high = shm->slot_count;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
    if (shm->entries[i].state == GRIDLOCK_PMPI_SLOT_ACTIVE &&
        shm->entries[i].request_ptr == req_ptr) {
      shm->entries[i].state = GRIDLOCK_PMPI_SLOT_COMPLETED;
    }
  }
  gridlock_pmpi_on_request_completed_locked(shm, req_ptr);
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

int MPI_Init(int* argc, char*** argv) {
  const int rc = PMPI_Init(argc, argv);
  if (rc == MPI_SUCCESS) {
    gridlock_pmpi_init_shm_once();
    gridlock_pmpi_replay_init();
    record_comm_create(MPI_COMM_WORLD, MPI_COMM_NULL, GRIDLOCK_PMPI_COMM_WORLD, -1, 0, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Init_thread(int* argc, char*** argv, int required, int* provided) {
  const int rc = PMPI_Init_thread(argc, argv, required, provided);
  if (rc == MPI_SUCCESS) {
    gridlock_pmpi_init_shm_once();
    gridlock_pmpi_replay_init();
    record_comm_create(MPI_COMM_WORLD, MPI_COMM_NULL, GRIDLOCK_PMPI_COMM_WORLD, -1, 0, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Comm_split(MPI_Comm comm, int color, int key, MPI_Comm* newcomm) {
  const int rc = PMPI_Comm_split(comm, color, key, newcomm);
  if (rc == MPI_SUCCESS && newcomm && *newcomm != MPI_COMM_NULL) {
    record_comm_create(*newcomm, comm, GRIDLOCK_PMPI_COMM_SPLIT, color, key, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Comm_split_type(MPI_Comm comm, int split_type, int key, MPI_Info info, MPI_Comm* newcomm) {
  const int rc = PMPI_Comm_split_type(comm, split_type, key, info, newcomm);
  if (rc == MPI_SUCCESS && newcomm && *newcomm != MPI_COMM_NULL) {
    record_comm_create(*newcomm, comm, GRIDLOCK_PMPI_COMM_SPLIT_TYPE, split_type, key, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Comm_create(MPI_Comm comm, MPI_Group group, MPI_Comm* newcomm) {
  const int rc = PMPI_Comm_create(comm, group, newcomm);
  if (rc == MPI_SUCCESS && newcomm && *newcomm != MPI_COMM_NULL) {
    record_comm_create(*newcomm, comm, GRIDLOCK_PMPI_COMM_CREATE, -1, 0, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Comm_create_group(MPI_Comm comm, MPI_Group group, int tag, MPI_Comm* newcomm) {
  const int rc = PMPI_Comm_create_group(comm, group, tag, newcomm);
  if (rc == MPI_SUCCESS && newcomm && *newcomm != MPI_COMM_NULL) {
    record_comm_create(*newcomm, comm, GRIDLOCK_PMPI_COMM_CREATE_GRP, tag, 0, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Comm_dup(MPI_Comm comm, MPI_Comm* newcomm) {
  const int rc = PMPI_Comm_dup(comm, newcomm);
  if (rc == MPI_SUCCESS && newcomm && *newcomm != MPI_COMM_NULL) {
    record_comm_create(*newcomm, comm, GRIDLOCK_PMPI_COMM_DUP, -1, 0, 0, NULL, NULL);
  }
  return rc;
}

int MPI_Cart_create(MPI_Comm comm_old, int ndims, const int dims[], const int periods[],
                    int reorder, MPI_Comm* comm_cart) {
  const int rc = PMPI_Cart_create(comm_old, ndims, dims, periods, reorder, comm_cart);
  if (rc == MPI_SUCCESS && comm_cart && *comm_cart != MPI_COMM_NULL) {
    record_comm_create(*comm_cart, comm_old, GRIDLOCK_PMPI_COMM_CART, -1, reorder, ndims, dims, periods);
  }
  return rc;
}

int MPI_Comm_free(MPI_Comm* comm) {
  const MPI_Comm prev = comm ? *comm : MPI_COMM_NULL;
  const int rc = PMPI_Comm_free(comm);
  if (rc == MPI_SUCCESS && prev != MPI_COMM_NULL) {
    record_comm_free(prev);
  }
  return rc;
}

int MPI_Isend(const void* buf, int count, MPI_Datatype datatype, int dest, int tag,
              MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_ISEND, dest, tag, bytes,
                                     buf, count, datatype, comm, (uint64_t)(uintptr_t)request, ret_addr);
  const int rc = PMPI_Isend(buf, count, datatype, dest, tag, comm, request);
  if (rc != MPI_SUCCESS) complete_slot_index(slot);
  return rc;
}

int MPI_Irecv(void* buf, int count, MPI_Datatype datatype, int source, int tag,
              MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  int eff_source = source;
  int eff_tag = tag;
  gridlock_pmpi_replay_before_recv(&eff_source, &eff_tag, 1);
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_IRECV, eff_source, eff_tag, bytes,
                                     buf, count, datatype, comm, (uint64_t)(uintptr_t)request, ret_addr);
  const int rc = PMPI_Irecv(buf, count, datatype, eff_source, eff_tag, comm, request);
  if (rc != MPI_SUCCESS) complete_slot_index(slot);
  return rc;
}

int MPI_Send(const void* buf, int count, MPI_Datatype datatype, int dest, int tag,
             MPI_Comm comm) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_SEND, dest, tag, bytes,
                                     buf, count, datatype, comm, 0u, ret_addr);
  const int rc = PMPI_Send(buf, count, datatype, dest, tag, comm);
  complete_slot_index(slot);
  return rc;
}

int MPI_Recv(void* buf, int count, MPI_Datatype datatype, int source, int tag,
             MPI_Comm comm, MPI_Status* status) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  int eff_source = source;
  int eff_tag = tag;
  gridlock_pmpi_replay_before_recv(&eff_source, &eff_tag, 0);
  const uint64_t bytes = gridlock_pmpi_compute_payload_bytes(count, datatype);
  const int slot = record_slot_begin(GRIDLOCK_PMPI_OP_RECV, eff_source, eff_tag, bytes,
                                     buf, count, datatype, comm, 0u, ret_addr);
  MPI_Status local_st;
  MPI_Status* use_st = (status == MPI_STATUS_IGNORE || !status) ? &local_st : status;
  const int rc = PMPI_Recv(buf, count, datatype, eff_source, eff_tag, comm, use_st);
  if (rc == MPI_SUCCESS) {
    gridlock_pmpi_replay_after_recv(source, tag, use_st, 0);
  }
  complete_slot_index(slot);
  return rc;
}

int MPI_Wait(MPI_Request* request, MPI_Status* status) {
  const uint64_t req_ptr = (uint64_t)(uintptr_t)request;
  const int rc = PMPI_Wait(request, status);
  if (rc == MPI_SUCCESS) gridlock_pmpi_complete_request_ptr(req_ptr);
  return rc;
}

int MPI_Waitall(int count, MPI_Request array_of_requests[], MPI_Status array_of_statuses[]) {
  const int rc = PMPI_Waitall(count, array_of_requests, array_of_statuses);
  if (rc == MPI_SUCCESS && array_of_requests && count > 0) {
    for (int i = 0; i < count; ++i) {
      gridlock_pmpi_complete_request_ptr((uint64_t)(uintptr_t)&array_of_requests[i]);
    }
  }
  return rc;
}

int MPI_Test(MPI_Request* request, int* flag, MPI_Status* status) {
  const uint64_t req_ptr = (uint64_t)(uintptr_t)request;
  const int rc = gridlock_pmpi_replay_test(request, flag, status);
  if (rc == MPI_SUCCESS && flag && *flag != 0) gridlock_pmpi_complete_request_ptr(req_ptr);
  return rc;
}

int MPI_Finalize(void) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (shm) {
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    shm->in_finalize = 1u;
    const uint32_t high = shm->slot_count;
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_SLOTS; ++i) {
      if (shm->entries[i].state == GRIDLOCK_PMPI_SLOT_ACTIVE &&
          shm->entries[i].request_ptr != 0u) {
        shm->entries[i].state = GRIDLOCK_PMPI_SLOT_ORPHANED_FINALIZE;
      }
    }
    gridlock_pmpi_on_finalize_rma_locked(shm);
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  gridlock_pmpi_replay_finalize();
  return PMPI_Finalize();
}

__attribute__((destructor)) static void gridlock_pmpi_fini(void) {
  gridlock_pmpi_replay_finalize();
  gridlock_pmpi_lock();
  gridlock_pmpi_rank_shm_t* shm = __atomic_exchange_n(&g_shm, NULL, __ATOMIC_ACQ_REL);
  gridlock_pmpi_unlock();
  if (shm) {
    munmap(shm, sizeof(gridlock_pmpi_rank_shm_t));
  }
  if (!g_host_managed && g_shm_name[0] != '\0') {
    shm_unlink(g_shm_name);
  }
}
