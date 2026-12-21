# MPI Message Queue (`MPIR` / `mqs_`) & Derived `MPI_Datatype` Inspector

GridLock's **MPI Message Queue Inspector** (`MpiQueueAnalyzer` + `MpiDatatypeRegistry` + `MpiMessageQueueWidget`) diagnoses point-to-point stalls, tag mismatches, off-by-one partner ranks, derived `MPI_Datatype` signature mismatches, and unexpected message backlogs. In active debug sessions, `MpiQueueAnalyzer` reads queue state from GridLock's optional `libgridlock_pmpi.so` shared-memory sidecar when enabled, or falls back to GDB probes when the sidecar is inactive. The repository also contains an `MPIR` / `mqs_` adapter (`MpirMessageQueueAdapter`) targeting `libompi_dbg_msgq.so` and `libtvmpich.so`, though vendor DLL integration is unverified in production.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/mpi_message_queue_inspector-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/mpi_message_queue_inspector-light.png">
  <img alt="MPI Message Queue Inspector showing posted receives, pending sends, unexpected messages, derived datatype payload previews, and mismatch diagnostics" src="screenshots/mpi_message_queue_inspector-dark.png">
</picture>

---

## Derived `MPI_Datatype` Payload Decoding & Signature Validation

When the optional `libgridlock_pmpi.so` sidecar is active, GridLock tracks custom datatypes constructed via `MPI_Type_contiguous`, `MPI_Type_vector`, `MPI_Type_indexed`, `MPI_Type_create_struct`, `MPI_Type_create_subarray`, `MPI_Type_commit`, and `MPI_Type_free` (`MpiDatatypeRegistry`):

1. **Leading Element Payload Previews (`DATATYPE / PREVIEW`):**
   * On `MPI_Send` / `MPI_Isend`, the interposer captures up to 64 bounds-checked leading bytes (copying only provably contiguous fields/blocks without reading across unallocated holes) and decodes leading values directly in column 9 of **Unified & Requests** - for example, `vector(2,2,4,f64): [1.5, 2.25, 3.75, 4]` or `struct{i32,f64}: [{i32=42, f64=3.125}]`.
2. **Sender vs. Receiver Type-Signature Validation (`DATATYPE MISMATCH`):**
   * `MpiQueueAnalyzer` recursively flattens nested derived signatures into canonical primitive scalar type-maps (with nesting-depth and overflow guards) so structurally equivalent transfers (`vector(2,2,4,f64)` x1 -> `f64` x4 or `contiguous(4,f64)` x1) validate cleanly while incompatible signatures (`struct{i32,f64}` x1 -> `f64` x2) or receive-buffer truncations highlight both endpoints in crimson (`DATATYPE MISMATCH`).

---

## Active Data Sources & `MPIR` / `mqs_` Adapter Status

1. **Active Path (`MpiQueueAnalyzer`):** On rank stops, GridLock reads posted receives, pending sends, and unexpected messages from the `libgridlock_pmpi.so` shared-memory session when a sidecar prefix is active (`ingestSharedMemorySession`). When no shared-memory prefix is active, it falls back to GDB probes (`probeRankViaGdb`). If neither source yields queue records (for example, the sidecar is disabled, no paused rank is attached, or the MPI runtime blocks the probe), queue tabs remain empty rather than fabricating entries.
2. **Vendor `MPIR` / `mqs_` Adapter (`src/core/hpc/mpir/`, Unverified in Production):** `MpirMessageQueueAdapter` implements `mpi_interface.h` (`mqs_*`) dynamic loading via `dlopen(..., RTLD_LAZY | RTLD_LOCAL)` for OpenMPI (`libompi_dbg_msgq.so`) and MPICH (`libtvmpich.so`), bridging `mqs_fetch_data`, `mqs_target_to_host`, and `mqs_find_symbol` callbacks to GDB/MI memory reads and symbol lookups. It is not wired as the active `MpiQueueAnalyzer` collection path and vendor DLL integration has not been verified in production; `IMpiQueueProvider` supports mock injection for automated tests.

---

## Queue Tabs & Inspection Workflow

Open **MPI Diagnostics** (`Alt+5`) and select the **MPI Message Queues** sub-view to inspect all live point-to-point queues across ranks:

| Tab | Columns | What to Look For |
| :--- | :--- | :--- |
| **Unified & Requests** | `Rank`, `Peer`, `Direction`, `Tag`, `Bytes`, `Request`, `Callsite`, `Status`, `Datatype / Preview` | Combined view of queues, decoded leading payload elements for predefined & derived `MPI_Datatype`s, open `MPI_Request` handles (`MPI_Isend`/`MPI_Irecv`), and automated tag/partner/datatype mismatch & orphan diagnostics. |
| **Posted Receives** | `Rank`, `Comm`, `Source`, `Tag`, `Buffer Addr`, `Bytes`, `Status` | Receives waiting for an incoming matching send (`MPI_Irecv` / `MPI_Recv`). |
| **Pending Sends** | `Rank`, `Comm`, `Dest`, `Tag`, `Buffer Addr`, `Bytes`, `Status` | Outgoing sends blocked waiting for receiver handshake or buffer completion. |
| **Unexpected Messages** | `Rank`, `Comm`, `Source`, `Tag`, `Buffer Addr`, `Bytes`, `Age / Match Hint` | Messages that arrived at a rank without a matching posted receive-the most common root cause of point-to-point deadlocks and tag mismatches. |
| **2D Comm Matrix** | `Src R0..R(N-1)` × `Dst R0..R(N-1)` | Interactive $N \times N$ traffic heatmap showing pending + unexpected counts per `(Sender, Receiver)` rank pair. |

### One-Click Buffer Memory Inspection
Click any non-zero **`Buffer Addr`** cell (`0x...`) in **Posted Receives**, **Pending Sends**, or **Unexpected Messages** to jump **Memory View** directly to that rank and payload buffer address.

---

## 2D Rank-by-Rank Communication Matrix

The **2D Comm Matrix** tab renders an interactive $N \times N$ grid with **Sender Rank** rows and **Receiver Rank** columns:

* **Green cells:** Matched traffic where pending sends and posted receives align cleanly.
* **Amber cells:** Asymmetric pending traffic (sends without matching receives, or posted receives waiting on an unposted peer).
* **Red cells (`count (unexp!)`):** Pairs with one or more **Unexpected Messages** explaining why a rank is stalled.
* **Click-to-Filter:** Click any `(Src Ri, Dst Rj)` cell to filter all queue tables exclusively to traffic from Rank `i` to Rank `j`. Click the **`Filter: Ri -> Rj ✕`** chip in the top strip to clear the pair filter.

---

## Troubleshooting Stalled Ranks

1. Pause the stalled MPI job (`F6` or **Pause All**) and inspect **Server Rack View** to identify waiting ranks.
2. Open **MPI Diagnostics -> MPI Message Queues -> 2D Comm Matrix** to spot red or amber `(src, dst)` cells.
3. Click the highlighted cell to filter **Posted Receives**, **Pending Sends**, and **Unexpected Messages** to that exact rank pair.
4. Compare the **`Tag`**, **`Comm`**, and **`Bytes`** columns to identify tag typos, wrong communicator handles, or off-by-one partner ranks, and click **`Buffer Addr`** to inspect the in-flight payload in **Memory View**.

---

## Related Guides

* [MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis)
* [Server Rack View](Server-Rack-View)
* [Registers and SIMD Vector Inspection](Registers-and-SIMD-Inspection)
* [Tutorials Walkthrough](Tutorials-Walkthrough)
