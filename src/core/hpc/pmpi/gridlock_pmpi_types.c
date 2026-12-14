/**
 * @file gridlock_pmpi_types.c
 * @brief Thread-safe PMPI derived `MPI_Datatype` registry, bounded payload preview capture,
 *        and per-communicator blocking/non-blocking collective interceptors.
 */

#define _GNU_SOURCE
#include "core/hpc/pmpi/gridlock_pmpi_internal.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct comm_coll_seq_slot_t {
  uint64_t comm_handle;
  uint32_t seq;
  uint32_t used;
} comm_coll_seq_slot_t;

static comm_coll_seq_slot_t g_comm_coll_seq[GRIDLOCK_PMPI_MAX_COMMS];
static uint32_t g_coll_write_idx = 0u;

static uint64_t now_monotonic_ns(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int32_t clamp_i64_to_i32(int64_t v) {
  if (v < 0) return 0;
  if (v > (int64_t)INT32_MAX) return INT32_MAX;
  return (int32_t)v;
}

static uint64_t scalar_byte_size(uint32_t sc) {
  switch (sc) {
    case GRIDLOCK_PMPI_SCALAR_I8:
    case GRIDLOCK_PMPI_SCALAR_U8: return 1u;
    case GRIDLOCK_PMPI_SCALAR_I16:
    case GRIDLOCK_PMPI_SCALAR_U16: return 2u;
    case GRIDLOCK_PMPI_SCALAR_I32:
    case GRIDLOCK_PMPI_SCALAR_U32:
    case GRIDLOCK_PMPI_SCALAR_F32: return 4u;
    case GRIDLOCK_PMPI_SCALAR_I64:
    case GRIDLOCK_PMPI_SCALAR_U64:
    case GRIDLOCK_PMPI_SCALAR_F64: return 8u;
    default: return 0u;
  }
}

static uint32_t next_comm_coll_seq_locked(uint64_t comm_handle) {
  int free_idx = -1;
  for (uint32_t i = 0u; i < GRIDLOCK_PMPI_MAX_COMMS; ++i) {
    if (g_comm_coll_seq[i].used && g_comm_coll_seq[i].comm_handle == comm_handle) {
      return g_comm_coll_seq[i].seq++;
    }
    if (!g_comm_coll_seq[i].used && free_idx < 0) free_idx = (int)i;
  }
  if (free_idx >= 0) {
    g_comm_coll_seq[free_idx].used = 1u;
    g_comm_coll_seq[free_idx].comm_handle = comm_handle;
    g_comm_coll_seq[free_idx].seq = 1u;
    return 0u;
  }
  return g_coll_write_idx;
}

void gridlock_pmpi_reset_comm_coll_seq_locked(uint64_t comm_handle) {
  for (uint32_t i = 0u; i < GRIDLOCK_PMPI_MAX_COMMS; ++i) {
    if (g_comm_coll_seq[i].used && g_comm_coll_seq[i].comm_handle == comm_handle) {
      g_comm_coll_seq[i].used = 0u;
      g_comm_coll_seq[i].comm_handle = 0u;
      g_comm_coll_seq[i].seq = 0u;
    }
  }
}

static uint32_t classify_predefined_dtype(MPI_Datatype dt, char* out_sig, size_t cap) {
  uint32_t sc = GRIDLOCK_PMPI_SCALAR_UNKNOWN;
  const char* name = "opaque";
  if (dt == MPI_CHAR || dt == MPI_SIGNED_CHAR || dt == MPI_INT8_T) {
    sc = GRIDLOCK_PMPI_SCALAR_I8; name = "i8";
  } else if (dt == MPI_BYTE || dt == MPI_UNSIGNED_CHAR || dt == MPI_UINT8_T) {
    sc = GRIDLOCK_PMPI_SCALAR_U8; name = "u8";
  } else if (dt == MPI_SHORT || dt == MPI_INT16_T) {
    sc = GRIDLOCK_PMPI_SCALAR_I16; name = "i16";
  } else if (dt == MPI_UNSIGNED_SHORT || dt == MPI_UINT16_T) {
    sc = GRIDLOCK_PMPI_SCALAR_U16; name = "u16";
  } else if (dt == MPI_INT || dt == MPI_INT32_T) {
    sc = GRIDLOCK_PMPI_SCALAR_I32; name = "i32";
  } else if (dt == MPI_UNSIGNED || dt == MPI_UINT32_T) {
    sc = GRIDLOCK_PMPI_SCALAR_U32; name = "u32";
  } else if (dt == MPI_LONG) {
    sc = sizeof(long) == 8u ? GRIDLOCK_PMPI_SCALAR_I64 : GRIDLOCK_PMPI_SCALAR_I32;
    name = sizeof(long) == 8u ? "i64" : "i32";
  } else if (dt == MPI_UNSIGNED_LONG) {
    sc = sizeof(unsigned long) == 8u ? GRIDLOCK_PMPI_SCALAR_U64 : GRIDLOCK_PMPI_SCALAR_U32;
    name = sizeof(unsigned long) == 8u ? "u64" : "u32";
  } else if (dt == MPI_LONG_LONG || dt == MPI_INT64_T) {
    sc = GRIDLOCK_PMPI_SCALAR_I64; name = "i64";
  } else if (dt == MPI_UNSIGNED_LONG_LONG || dt == MPI_UINT64_T) {
    sc = GRIDLOCK_PMPI_SCALAR_U64; name = "u64";
  } else if (dt == MPI_FLOAT) {
    sc = GRIDLOCK_PMPI_SCALAR_F32; name = "f32";
  } else if (dt == MPI_DOUBLE) {
    sc = GRIDLOCK_PMPI_SCALAR_F64; name = "f64";
  }
  if (out_sig && cap > 0u) gridlock_pmpi_copy_cstr(out_sig, cap, name);
  return sc;
}

static const gridlock_pmpi_dtype_entry_t* find_dtype_entry_locked(MPI_Datatype dt) {
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm || dt == MPI_DATATYPE_NULL) return NULL;
  const uint64_t handle = (uint64_t)(uintptr_t)dt;
  const uint32_t limit = shm->dtype_count < GRIDLOCK_PMPI_MAX_DTYPES
                             ? shm->dtype_count
                             : GRIDLOCK_PMPI_MAX_DTYPES;
  for (uint32_t i = 0u; i < limit; ++i) {
    if (shm->dtypes[i].active && shm->dtypes[i].dtype_handle == handle) {
      return &shm->dtypes[i];
    }
  }
  return NULL;
}

uint32_t gridlock_pmpi_format_dtype_signature_locked(MPI_Datatype dt, char* out_sig, size_t cap) {
  const gridlock_pmpi_dtype_entry_t* ent = find_dtype_entry_locked(dt);
  if (ent && ent->sig_utf8[0] != '\0') {
    if (out_sig && cap > 0u) gridlock_pmpi_copy_cstr(out_sig, cap, ent->sig_utf8);
    return ent->base_scalar;
  }
  return classify_predefined_dtype(dt, out_sig, cap);
}

static uint32_t format_dtype_signature_unlocked(MPI_Datatype dt, char* out_sig, size_t cap) {
  gridlock_pmpi_lock();
  const uint32_t sc = gridlock_pmpi_format_dtype_signature_locked(dt, out_sig, cap);
  gridlock_pmpi_unlock();
  return sc;
}

uint32_t gridlock_pmpi_capture_preview_bytes(const void* buf, int count, MPI_Datatype datatype,
                                             uint8_t* out_buf, uint32_t out_cap) {
  if (!buf || !out_buf || out_cap == 0u || buf == MPI_BOTTOM || buf == MPI_IN_PLACE ||
      count <= 0 || datatype == MPI_DATATYPE_NULL) {
    return 0u;
  }
  if (out_cap > GRIDLOCK_PMPI_PREVIEW_BYTES) out_cap = GRIDLOCK_PMPI_PREVIEW_BYTES;

  int dt_size = 0;
  MPI_Aint lb = 0, ext = 0, true_lb = 0, true_ext = 0;
  if (PMPI_Type_size(datatype, &dt_size) != MPI_SUCCESS || dt_size <= 0 ||
      PMPI_Type_get_extent(datatype, &lb, &ext) != MPI_SUCCESS || ext < 0 ||
      PMPI_Type_get_true_extent(datatype, &true_lb, &true_ext) != MPI_SUCCESS ||
      true_lb != 0 || true_ext <= 0) {
    return 0u;
  }

  /* Contiguous fast path: true_lb == 0 and no holes inside a single element. */
  if ((uint64_t)true_ext == (uint64_t)dt_size) {
    uint64_t span = (uint64_t)dt_size;
    if (count > 1 && (uint64_t)ext == (uint64_t)dt_size) {
      const uint64_t max_elems = (uint64_t)out_cap / (uint64_t)dt_size + 1u;
      const uint64_t c = (uint64_t)count < max_elems ? (uint64_t)count : max_elems;
      span = c * (uint64_t)dt_size;
    }
    const uint32_t n = (uint32_t)(span < (uint64_t)out_cap ? span : (uint64_t)out_cap);
    memcpy(out_buf, buf, n);
    return n;
  }

  /* Non-contiguous derived type: copy ONLY explicitly bounded field/block spans (never holes). */
  gridlock_pmpi_dtype_entry_t desc;
  int found = 0;
  gridlock_pmpi_lock();
  const gridlock_pmpi_dtype_entry_t* ent = find_dtype_entry_locked(datatype);
  if (ent) {
    desc = *ent;
    found = 1;
  }
  gridlock_pmpi_unlock();
  if (!found || desc.field_count == 0u) return 0u;

  memset(out_buf, 0, out_cap);
  const uint8_t* src = (const uint8_t*)buf;
  const uint64_t max_valid = (uint64_t)true_ext < (uint64_t)out_cap ? (uint64_t)true_ext : (uint64_t)out_cap;
  uint32_t high_water = 0u;
  const uint32_t fc = desc.field_count < GRIDLOCK_PMPI_MAX_TYPE_FIELDS
                          ? desc.field_count
                          : GRIDLOCK_PMPI_MAX_TYPE_FIELDS;
  for (uint32_t i = 0u; i < fc; ++i) {
    const uint64_t sc_sz = scalar_byte_size(desc.field_scalars[i]);
    if (sc_sz == 0u || desc.field_counts[i] <= 0) continue;
    const uint64_t off = desc.field_offsets[i];
    if (off >= max_valid) continue;
    const uint64_t avail = max_valid - off;
    const uint64_t max_cnt = avail / sc_sz;
    const uint64_t cnt = (uint64_t)desc.field_counts[i] < max_cnt
                             ? (uint64_t)desc.field_counts[i]
                             : max_cnt;
    const uint64_t span = cnt * sc_sz;
    if (span == 0u) continue;
    memcpy(out_buf + off, src + off, (size_t)span);
    if ((uint32_t)(off + span) > high_water) high_water = (uint32_t)(off + span);
  }
  return high_water;
}

static int alloc_dtype_slot_locked(gridlock_pmpi_rank_shm_t* shm, uint64_t handle) {
  const uint32_t high = shm->dtype_count;
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_DTYPES; ++i) {
    if (shm->dtypes[i].active && shm->dtypes[i].dtype_handle == handle) return (int)i;
  }
  for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_DTYPES; ++i) {
    if (!shm->dtypes[i].active) return (int)i;
  }
  if (high < GRIDLOCK_PMPI_MAX_DTYPES) {
    shm->dtype_count = high + 1u;
    return (int)high;
  }
  return -1;
}

static void query_dtype_size_extent(MPI_Datatype dt, uint64_t* out_size, uint64_t* out_extent) {
  *out_size = 0u;
  *out_extent = 0u;
  int sz = 0;
  MPI_Aint lb = 0, ext = 0;
  if (PMPI_Type_size(dt, &sz) == MPI_SUCCESS && sz > 0) *out_size = (uint64_t)sz;
  if (PMPI_Type_get_extent(dt, &lb, &ext) == MPI_SUCCESS && ext > 0) *out_extent = (uint64_t)ext;
}

static void record_simple_dtype(MPI_Datatype newtype, MPI_Datatype oldtype, uint32_t kind,
                                int32_t total_elems, const char* sig_str, const char* name_str,
                                uint32_t field_count, const uint64_t* f_off,
                                const uint32_t* f_sc, const int32_t* f_cnt) {
  if (newtype == MPI_DATATYPE_NULL) return;
  gridlock_pmpi_init_shm_once();
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm) return;

  uint64_t type_size = 0u, extent = 0u;
  query_dtype_size_extent(newtype, &type_size, &extent);
  const uint64_t handle = (uint64_t)(uintptr_t)newtype;

  gridlock_pmpi_lock();
  char old_sig[48] = {0};
  const uint32_t base_sc = oldtype != MPI_DATATYPE_NULL
                               ? gridlock_pmpi_format_dtype_signature_locked(oldtype, old_sig, sizeof(old_sig))
                               : GRIDLOCK_PMPI_SCALAR_UNKNOWN;
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  const int idx = alloc_dtype_slot_locked(shm, handle);
  if (idx >= 0) {
    gridlock_pmpi_dtype_entry_t* d = &shm->dtypes[idx];
    memset(d, 0, sizeof(*d));
    d->kind = kind;
    d->base_scalar = base_sc;
    d->dtype_handle = handle;
    d->type_size = type_size;
    d->extent = extent;
    d->elem_count = total_elems;
    const uint32_t fc = field_count < GRIDLOCK_PMPI_MAX_TYPE_FIELDS ? field_count : GRIDLOCK_PMPI_MAX_TYPE_FIELDS;
    d->field_count = fc;
    for (uint32_t i = 0u; i < fc; ++i) {
      d->field_offsets[i] = f_off[i];
      d->field_scalars[i] = f_sc[i];
      d->field_counts[i] = f_cnt[i];
    }
    gridlock_pmpi_copy_cstr(d->sig_utf8, sizeof(d->sig_utf8), sig_str);
    gridlock_pmpi_copy_cstr(d->name_utf8, sizeof(d->name_utf8), name_str);
    __atomic_store_n(&d->active, 1u, __ATOMIC_RELEASE);
  }
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

int MPI_Type_contiguous(int count, MPI_Datatype oldtype, MPI_Datatype* newtype) {
  const int rc = PMPI_Type_contiguous(count, oldtype, newtype);
  if (rc == MPI_SUCCESS && newtype && *newtype != MPI_DATATYPE_NULL) {
    char old_sig[48] = {0};
    const uint32_t sc = format_dtype_signature_unlocked(oldtype, old_sig, sizeof(old_sig));
    char sig_buf[96] = {0};
    snprintf(sig_buf, sizeof(sig_buf), "contiguous(%d,%s)", count, old_sig);
    uint64_t off[1] = {0u};
    uint32_t fsc[1] = {sc};
    int32_t fcnt[1] = {clamp_i64_to_i32((int64_t)count)};
    record_simple_dtype(*newtype, oldtype, GRIDLOCK_PMPI_DTYPE_CONTIGUOUS, fcnt[0],
                        sig_buf, "contiguous", 1u, off, fsc, fcnt);
  }
  return rc;
}

int MPI_Type_vector(int count, int blocklength, int stride, MPI_Datatype oldtype, MPI_Datatype* newtype) {
  const int rc = PMPI_Type_vector(count, blocklength, stride, oldtype, newtype);
  if (rc == MPI_SUCCESS && newtype && *newtype != MPI_DATATYPE_NULL) {
    char old_sig[48] = {0};
    const uint32_t sc = format_dtype_signature_unlocked(oldtype, old_sig, sizeof(old_sig));
    MPI_Aint lb = 0, old_ext = 0;
    (void)PMPI_Type_get_extent(oldtype, &lb, &old_ext);
    uint64_t off[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    uint32_t fsc[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    int32_t fcnt[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    const uint32_t fc = (count > 0 && (uint32_t)count < GRIDLOCK_PMPI_MAX_TYPE_FIELDS)
                            ? (uint32_t)count
                            : (count > 0 ? GRIDLOCK_PMPI_MAX_TYPE_FIELDS : 0u);
    for (uint32_t b = 0u; b < fc; ++b) {
      off[b] = (old_ext > 0 && stride >= 0) ? (uint64_t)b * (uint64_t)stride * (uint64_t)old_ext : 0u;
      fsc[b] = sc;
      fcnt[b] = clamp_i64_to_i32((int64_t)blocklength);
    }
    char sig_buf[112] = {0};
    snprintf(sig_buf, sizeof(sig_buf), "vector(%d,%d,%d,%s)", count, blocklength, stride, old_sig);
    const int32_t total = clamp_i64_to_i32((int64_t)count * (int64_t)blocklength);
    record_simple_dtype(*newtype, oldtype, GRIDLOCK_PMPI_DTYPE_VECTOR, total,
                        sig_buf, "vector", fc, off, fsc, fcnt);
  }
  return rc;
}

int MPI_Type_indexed(int count, const int array_of_blocklengths[], const int array_of_displacements[],
                     MPI_Datatype oldtype, MPI_Datatype* newtype) {
  const int rc = PMPI_Type_indexed(count, array_of_blocklengths, array_of_displacements, oldtype, newtype);
  if (rc == MPI_SUCCESS && newtype && *newtype != MPI_DATATYPE_NULL) {
    char old_sig[48] = {0};
    const uint32_t sc = format_dtype_signature_unlocked(oldtype, old_sig, sizeof(old_sig));
    MPI_Aint lb = 0, old_ext = 0;
    (void)PMPI_Type_get_extent(oldtype, &lb, &old_ext);
    int64_t total = 0;
    uint64_t off[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    uint32_t fsc[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    int32_t fcnt[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    uint32_t fc = 0u;
    for (int i = 0; i < count; ++i) {
      const int bl = (array_of_blocklengths && array_of_blocklengths[i] > 0) ? array_of_blocklengths[i] : 0;
      total += (int64_t)bl;
      if (fc < GRIDLOCK_PMPI_MAX_TYPE_FIELDS && array_of_blocklengths && array_of_displacements) {
        off[fc] = (old_ext > 0 && array_of_displacements[i] >= 0)
                      ? (uint64_t)array_of_displacements[i] * (uint64_t)old_ext
                      : 0u;
        fsc[fc] = sc;
        fcnt[fc] = (int32_t)bl;
        ++fc;
      }
    }
    const int32_t clamped_total = clamp_i64_to_i32(total);
    char sig_buf[96] = {0};
    snprintf(sig_buf, sizeof(sig_buf), "indexed(%d,%s)", (int)clamped_total, old_sig);
    record_simple_dtype(*newtype, oldtype, GRIDLOCK_PMPI_DTYPE_INDEXED, clamped_total,
                        sig_buf, "indexed", fc, off, fsc, fcnt);
  }
  return rc;
}

int MPI_Type_create_struct(int count, const int array_of_blocklengths[], const MPI_Aint array_of_displacements[],
                           const MPI_Datatype array_of_types[], MPI_Datatype* newtype) {
  const int rc = PMPI_Type_create_struct(count, array_of_blocklengths, array_of_displacements, array_of_types, newtype);
  if (rc == MPI_SUCCESS && newtype && *newtype != MPI_DATATYPE_NULL) {
    char sig_buf[128] = "struct{";
    size_t pos = strlen(sig_buf);
    uint64_t off[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    uint32_t fsc[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    int32_t fcnt[GRIDLOCK_PMPI_MAX_TYPE_FIELDS] = {0};
    uint32_t fc = 0u;
    int64_t total = 0;
    for (int i = 0; i < count; ++i) {
      char fsig[48] = {0};
      const uint32_t sc = array_of_types
                              ? format_dtype_signature_unlocked(array_of_types[i], fsig, sizeof(fsig))
                              : 0u;
      const int bl = (array_of_blocklengths && array_of_blocklengths[i] > 0) ? array_of_blocklengths[i] : 1;
      total += (int64_t)bl;
      if (fc < GRIDLOCK_PMPI_MAX_TYPE_FIELDS) {
        off[fc] = (array_of_displacements && array_of_displacements[i] >= 0) ? (uint64_t)array_of_displacements[i] : 0u;
        fsc[fc] = sc;
        fcnt[fc] = (int32_t)bl;
        ++fc;
      }
      if (pos + 2u < sizeof(sig_buf)) {
        const int w = (bl > 1)
                          ? snprintf(sig_buf + pos, sizeof(sig_buf) - pos, "%s%s*%d", i > 0 ? "," : "", fsig, bl)
                          : snprintf(sig_buf + pos, sizeof(sig_buf) - pos, "%s%s", i > 0 ? "," : "", fsig);
        if (w > 0) pos += (size_t)w < sizeof(sig_buf) - pos ? (size_t)w : sizeof(sig_buf) - pos - 1u;
      }
    }
    if (pos + 1u < sizeof(sig_buf)) { sig_buf[pos++] = '}'; sig_buf[pos] = '\0'; }
    record_simple_dtype(*newtype, MPI_DATATYPE_NULL, GRIDLOCK_PMPI_DTYPE_STRUCT, clamp_i64_to_i32(total),
                        sig_buf, "struct", fc, off, fsc, fcnt);
  }
  return rc;
}

int MPI_Type_create_subarray(int ndims, const int array_of_sizes[], const int array_of_subsizes[],
                             const int array_of_starts[], int order, MPI_Datatype oldtype, MPI_Datatype* newtype) {
  const int rc = PMPI_Type_create_subarray(ndims, array_of_sizes, array_of_subsizes, array_of_starts, order, oldtype, newtype);
  if (rc == MPI_SUCCESS && newtype && *newtype != MPI_DATATYPE_NULL) {
    char old_sig[48] = {0};
    const uint32_t sc = format_dtype_signature_unlocked(oldtype, old_sig, sizeof(old_sig));
    int64_t total = 1;
    for (int d = 0; d < ndims; ++d) {
      const int64_t dim = (array_of_subsizes && array_of_subsizes[d] > 0) ? (int64_t)array_of_subsizes[d] : 1;
      if (total > (int64_t)INT32_MAX / dim) {
        total = (int64_t)INT32_MAX;
        break;
      }
      total *= dim;
    }
    const int32_t clamped_total = clamp_i64_to_i32(total);
    char sig_buf[96] = {0};
    snprintf(sig_buf, sizeof(sig_buf), "subarray(%d,%s)", (int)clamped_total, old_sig);
    uint64_t off[1] = {0u};
    uint32_t fsc[1] = {sc};
    int32_t fcnt[1] = {clamped_total};
    record_simple_dtype(*newtype, oldtype, GRIDLOCK_PMPI_DTYPE_SUBARRAY, clamped_total,
                        sig_buf, "subarray", 1u, off, fsc, fcnt);
  }
  return rc;
}

int MPI_Type_commit(MPI_Datatype* datatype) {
  const int rc = PMPI_Type_commit(datatype);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && datatype && *datatype != MPI_DATATYPE_NULL) {
    uint64_t type_size = 0u, extent = 0u;
    query_dtype_size_extent(*datatype, &type_size, &extent);
    const uint64_t handle = (uint64_t)(uintptr_t)(*datatype);
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    const uint32_t high = shm->dtype_count;
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_DTYPES; ++i) {
      if (shm->dtypes[i].active && shm->dtypes[i].dtype_handle == handle) {
        shm->dtypes[i].committed = 1u;
        if (type_size > 0u) shm->dtypes[i].type_size = type_size;
        if (extent > 0u) shm->dtypes[i].extent = extent;
        break;
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

int MPI_Type_free(MPI_Datatype* datatype) {
  const MPI_Datatype prev = datatype ? *datatype : MPI_DATATYPE_NULL;
  const int rc = PMPI_Type_free(datatype);
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (rc == MPI_SUCCESS && shm && prev != MPI_DATATYPE_NULL) {
    const uint64_t handle = (uint64_t)(uintptr_t)prev;
    gridlock_pmpi_lock();
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
    const uint32_t high = shm->dtype_count;
    for (uint32_t i = 0u; i < high && i < GRIDLOCK_PMPI_MAX_DTYPES; ++i) {
      if (shm->dtypes[i].active && shm->dtypes[i].dtype_handle == handle) {
        __atomic_store_n(&shm->dtypes[i].active, 0u, __ATOMIC_RELEASE);
      }
    }
    __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
    gridlock_pmpi_unlock();
  }
  return rc;
}

static void format_op_label(MPI_Op op, char* out, size_t cap) {
  if (op == MPI_OP_NULL) { gridlock_pmpi_copy_cstr(out, cap, ""); return; }
  if (op == MPI_SUM) { gridlock_pmpi_copy_cstr(out, cap, "MPI_SUM"); return; }
  if (op == MPI_PROD) { gridlock_pmpi_copy_cstr(out, cap, "MPI_PROD"); return; }
  if (op == MPI_MAX) { gridlock_pmpi_copy_cstr(out, cap, "MPI_MAX"); return; }
  if (op == MPI_MIN) { gridlock_pmpi_copy_cstr(out, cap, "MPI_MIN"); return; }
  if (op == MPI_LAND) { gridlock_pmpi_copy_cstr(out, cap, "MPI_LAND"); return; }
  if (op == MPI_LOR) { gridlock_pmpi_copy_cstr(out, cap, "MPI_LOR"); return; }
  if (op == MPI_BAND) { gridlock_pmpi_copy_cstr(out, cap, "MPI_BAND"); return; }
  if (op == MPI_BOR) { gridlock_pmpi_copy_cstr(out, cap, "MPI_BOR"); return; }
  if (op == MPI_LXOR) { gridlock_pmpi_copy_cstr(out, cap, "MPI_LXOR"); return; }
  if (op == MPI_BXOR) { gridlock_pmpi_copy_cstr(out, cap, "MPI_BXOR"); return; }
  if (op == MPI_MAXLOC) { gridlock_pmpi_copy_cstr(out, cap, "MPI_MAXLOC"); return; }
  if (op == MPI_MINLOC) { gridlock_pmpi_copy_cstr(out, cap, "MPI_MINLOC"); return; }
  snprintf(out, cap, "OP_0x%llx", (unsigned long long)(uintptr_t)op);
}

static void record_collective_call(const char* primitive, MPI_Comm comm, MPI_Op op,
                                   MPI_Datatype datatype, int count, int root,
                                   const void* sendbuf, const void* recvbuf,
                                   uint32_t is_nonblocking, uint64_t req_ptr,
                                   void* ret_addr) {
  gridlock_pmpi_init_shm_once();
  gridlock_pmpi_rank_shm_t* shm = gridlock_pmpi_get_shm();
  if (!shm) return;

  uint32_t flags = 0u;
  if (sendbuf == MPI_IN_PLACE || recvbuf == MPI_IN_PLACE) flags |= 1u;
  if (sendbuf != NULL && recvbuf != NULL && sendbuf == recvbuf && sendbuf != MPI_IN_PLACE) {
    flags |= 2u;
  }
  if (root >= 0 && strcmp(primitive, "MPI_Reduce") == 0) {
    int local_rank = g_gridlock_pmpi_rank;
    (void)PMPI_Comm_rank(comm, &local_rank);
    if (local_rank != root && (sendbuf == MPI_IN_PLACE || recvbuf == MPI_IN_PLACE)) {
      flags |= 4u;
    }
  } else if (strcmp(primitive, "MPI_Allreduce") == 0 || strcmp(primitive, "MPI_Iallreduce") == 0) {
    if (recvbuf == MPI_IN_PLACE) flags |= 4u;
  }

  /* Capture dladdr and monotonic timestamp outside lock and seqlock. */
  uint64_t caller_pc = 0u, elf_offset = 0u;
  char func_buf[64] = {0}, mod_buf[192] = {0}, op_buf[24] = {0};
  format_op_label(op, op_buf, sizeof(op_buf));
  gridlock_pmpi_capture_caller_info(ret_addr, &caller_pc, &elf_offset,
                                    func_buf, sizeof(func_buf), mod_buf, sizeof(mod_buf));
  const uint64_t enter_ns = now_monotonic_ns();
  const uint64_t comm_handle = (uint64_t)(uintptr_t)comm;

  gridlock_pmpi_lock();
  char comm_buf[32] = {0};
  char sig_buf[48] = {0};
  gridlock_pmpi_format_comm_label_locked(comm, comm_buf, sizeof(comm_buf));
  if (datatype != MPI_DATATYPE_NULL) {
    (void)gridlock_pmpi_format_dtype_signature_locked(datatype, sig_buf, sizeof(sig_buf));
  }

  const uint32_t seq = next_comm_coll_seq_locked(comm_handle);
  const uint32_t idx = (g_coll_write_idx++) % GRIDLOCK_PMPI_MAX_COLLECTIVES;

  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_ACQ_REL);
  if (idx >= shm->coll_count) shm->coll_count = idx + 1u;
  gridlock_pmpi_coll_entry_t* c = &shm->collectives[idx];
  memset(c, 0, sizeof(*c));
  c->is_nonblocking = is_nonblocking;
  c->seq_order = seq;
  c->in_place_flags = flags;
  c->rank = (int32_t)g_gridlock_pmpi_rank;
  c->root = (int32_t)root;
  c->elem_count = (int32_t)count;
  c->request_ptr = req_ptr;
  c->enter_ns = enter_ns;
  c->caller_pc = caller_pc;
  c->elf_offset = elf_offset;
  gridlock_pmpi_copy_cstr(c->primitive_utf8, sizeof(c->primitive_utf8), primitive);
  gridlock_pmpi_copy_cstr(c->comm_utf8, sizeof(c->comm_utf8), comm_buf);
  gridlock_pmpi_copy_cstr(c->op_utf8, sizeof(c->op_utf8), op_buf);
  gridlock_pmpi_copy_cstr(c->dtype_sig_utf8, sizeof(c->dtype_sig_utf8), sig_buf);
  gridlock_pmpi_copy_cstr(c->func_utf8, sizeof(c->func_utf8), func_buf);
  gridlock_pmpi_copy_cstr(c->module_utf8, sizeof(c->module_utf8), mod_buf);
  __atomic_store_n(&c->active, 1u, __ATOMIC_RELEASE);
  __atomic_fetch_add(&shm->seq, 1u, __ATOMIC_RELEASE);
  gridlock_pmpi_unlock();
}

int MPI_Barrier(MPI_Comm comm) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  record_collective_call("MPI_Barrier", comm, MPI_OP_NULL, MPI_DATATYPE_NULL, 0, -1, NULL, NULL, 0u, 0u, ret_addr);
  return PMPI_Barrier(comm);
}

int MPI_Bcast(void* buffer, int count, MPI_Datatype datatype, int root, MPI_Comm comm) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  record_collective_call("MPI_Bcast", comm, MPI_OP_NULL, datatype, count, root, buffer, NULL, 0u, 0u, ret_addr);
  return PMPI_Bcast(buffer, count, datatype, root, comm);
}

int MPI_Reduce(const void* sendbuf, void* recvbuf, int count, MPI_Datatype datatype,
               MPI_Op op, int root, MPI_Comm comm) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  record_collective_call("MPI_Reduce", comm, op, datatype, count, root, sendbuf, recvbuf, 0u, 0u, ret_addr);
  return PMPI_Reduce(sendbuf, recvbuf, count, datatype, op, root, comm);
}

int MPI_Allreduce(const void* sendbuf, void* recvbuf, int count, MPI_Datatype datatype,
                  MPI_Op op, MPI_Comm comm) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  record_collective_call("MPI_Allreduce", comm, op, datatype, count, -1, sendbuf, recvbuf, 0u, 0u, ret_addr);
  return PMPI_Allreduce(sendbuf, recvbuf, count, datatype, op, comm);
}

int MPI_Ibcast(void* buffer, int count, MPI_Datatype datatype, int root, MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  record_collective_call("MPI_Ibcast", comm, MPI_OP_NULL, datatype, count, root,
                         buffer, NULL, 1u, (uint64_t)(uintptr_t)request, ret_addr);
  return PMPI_Ibcast(buffer, count, datatype, root, comm, request);
}

int MPI_Iallreduce(const void* sendbuf, void* recvbuf, int count, MPI_Datatype datatype,
                   MPI_Op op, MPI_Comm comm, MPI_Request* request) {
  void* ret_addr = __builtin_extract_return_addr(__builtin_return_address(0));
  record_collective_call("MPI_Iallreduce", comm, op, datatype, count, -1,
                         sendbuf, recvbuf, 1u, (uint64_t)(uintptr_t)request, ret_addr);
  return PMPI_Iallreduce(sendbuf, recvbuf, count, datatype, op, comm, request);
}
