# Server Rack View

When an 8-rank or 64-rank MPI job stalls, you need to see at a glance which ranks are still running, which stopped at a breakpoint, and which are stuck in a deadlock without switching between terminals one by one. The **Server Rack** panel (in the right-hand dock alongside **Variables**, **Call Stack**, **Registers**, and **Watch**) displays every MPI rank as a compact blade card showing its status badge and live instruction address.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/server_rack_view_overview-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/server_rack_view_overview-light.png">
  <img alt="Server Rack View populated with 8 MPI ranks, communicator filter selector, and 2D Cartesian topology overlay" src="screenshots/server_rack_view_overview-dark.png">
</picture>

---

## Triage a Stalled Multi-Rank Run

**What you will do:** Spot stalled or deadlocked ranks across the cluster and focus one to inspect its state.

1. Pause execution (`F6` or **Debug -> Pause All Ranks**) if some ranks are still spinning while others are blocked.
2. Open the **Server Rack** tab in the right-hand dock.
3. Scan the color-coded badge on the top-right of each rank card:
   * Green **`RUN`** cards are still executing.
   * Amber **`BRK`** cards are paused at a breakpoint or manual halt.
   * Crimson **`DLOCK`** or **`DIV`** cards are flagged in a circular wait cycle or collective mismatch.
4. Click any rank card (or move between cards with the `Arrow`, `Home`, and `End` keys) to make it the active rank.

**What to look for:** The selected card highlights with a 2 px accent border, and every inspector panel synchronizes immediately to that rank:
* **Source Editor** scrolls to the rank's active line and refreshes inline variable values.
* **Disassembly & Control Flow Graph** jumps to the rank's `0x...` instruction address and highlights all peer rank locations across the graph.
* **Variables**, **Call Stack**, **Registers**, and **Memory** switch to the selected rank's frame and address space.

---

## Filter Large Rank Counts & Sub-Communicators

When debugging dozens of ranks (up to `256` single-host ranks), use the two-row filter bar along the top of the **Server Rack** panel to isolate outliers or focus on a specific sub-communicator:

1. **Execution State Filter Row:**
   * Click **`Deadlock`** to show only deadlocked (`DLOCK`) and diverged (`DIV`) ranks.
   * Click **`Stopped`** to view only paused or breakpoint-stopped (`BRK`) ranks.
   * Click **`Running`** to isolate ranks that are still actively executing (`RUN`).
   * Click **`All`** to restore every rank in the active communicator.
2. **Communicator Filter (`Comm:` Dropdown) & 2D/3D Cartesian Topology Overlay:**
   * When the optional `libgridlock_pmpi.so` sidecar tracks `MPI_Comm_split`, `MPI_Comm_split_type`, `MPI_Comm_create`, `MPI_Comm_create_group`, `MPI_Comm_dup`, or `MPI_Cart_create`, open the **`Comm:`** dropdown to filter **Server Rack** cards strictly to that communicator's member ranks (displaying each card's sub-communicator rank alongside its `MPI_COMM_WORLD` rank in its tooltip).
   * Selecting a communicator created by `MPI_Cart_create` automatically reveals the compact **Cartesian Topology** grid (`MpiCartesianGridWidget`) directly below the rank cards, displaying `(r, c)` / `(r, c, z)` coordinates, world/sub-rank IDs (`W0`, `r1 (W4)`), dashed periodic torus edges, live status borders, and a **`Z:`** slice spinner for 3D grids. Click any Cartesian cell to focus that rank across all panels.
   * Matching **Communicator Filter** dropdowns in **Differential Grid** (`Watch` dock) and **Call Stack (`Merged`)** let you correlate watch values and merged call stacks for the same sub-communicator.

### Dynamic Execution Rank Sub-Groups

**Why use it:** Step a single coordinator rank or only straggling workers forward without advancing ranks that have already reached an `MPI_Barrier` or `MPI_Waitall`.

1. On the main debugger toolbar during any multi-rank session (`np >= 2`), open the **Execution Scope** dropdown next to the rank spinner.
2. Select one of the dynamic sub-groups to govern **Continue** (`F5`), **Pause**, **Step Over** (`F10`), **Step Into** (`F11`), and **Step Out** (`Shift+F11`) while filtering **Server Rack** cards to matching active ranks:
   * **`All Ranks`:** Broadcasts execution commands to every active rank and shows all rank cards.
   * **`Rank k`:** Targets only the currently focused rank card.
   * **`Root (Rank 0)` / `Workers (1..N-1)`:** Controls Rank 0 independently from worker ranks during master/worker debugging.
   * **`Stopped` / `Diverged`:** Targets only paused ranks or ranks whose instruction pointer or state differs from the cluster majority.
   * **`Custom Subset...`:** Prompts for an arbitrary comma-and-range list such as `0, 2-5, 7`, clamping automatically to active ranks and ignoring any rank that has already exited.

---

## Use Per-Rank Context Actions

Right-click any rank card to act directly on that process:

1. Choose **`Focus Rank N (<BADGE>)`** to switch the active debugger focus to that rank.
2. If you have native plugins installed that target the rank list, open the **`Plugin Actions`** submenu to run custom per-rank diagnostics directly against the clicked rank.
3. Once a rank is focused, inspection panels (**Variables**, **Call Stack**, **Registers**, **Memory** with `Diff Ranks`, **Array & Field Plotter** via `Ctrl+Alt+G`, and **Pointer Graph**) display data for that rank. Focusing a rank card does **not** automatically change execution scope: check the **Execution Scope** dropdown on the toolbar before clicking **Continue**, **Step Over**, **Step Into**, or **Pause**, and choose **`Rank k`** to step only the focused rank.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/server_rack_view_filtered_context-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/server_rack_view_filtered_context-light.png">
  <img alt="Server Rack View filtered to deadlocked and diverged ranks with per-rank context menu" src="screenshots/server_rack_view_filtered_context-dark.png">
</picture>

---

## How Rank Updates Flow Through the Workspace

```mermaid
flowchart LR
    Session["MPI Debug Session (Ranks 0..N-1)"] -->|"Per-rank state & PC"| Rack["Server Rack Panel"]
    Filter["Filter Bar (All / Deadlock / Stopped / Running)"] --> Rack
    Rack -->|"All rank PCs"| Disasm["Disassembly & CFG Badges"]
    Rack -->|"Select rank card"| Focus["Active Rank Focus"]
    Focus --> Source["Source Editor & Inline Values"]
    Focus --> Vars["Variables & Call Stack Panels"]
    Focus --> LowLevel["Registers & Memory Panels"]
```

---

## Reference

### Rank Card Anatomy

Each `116 x 34 px` card displays:
* **Top-left (`RANK N`):** Zero-based MPI rank index.
* **Top-right (Status Pill):** Current execution state badge (table below).
* **Bottom row (`0x...`):** Current 64-bit instruction pointer (`RIP`) when active, cleared automatically when idle or exited.

### Execution State Badges

| State | Badge | Color | Meaning |
| :--- | :--- | :--- | :--- |
| Running | **`RUN`** | `#2ecc71` (Green) | Rank is actively executing instructions. |
| Stopped / Paused | **`BRK`** | `#f1c40f` (Amber) | Rank is paused at a breakpoint, signal, or manual pause. |
| Deadlocked | **`DLOCK`** | `#f44747` (Crimson) | Rank participates in a circular MPI wait-for cycle. |
| Diverged | **`DIV`** | `#f44747` (Crimson) | Rank diverged onto a different collective or control-flow path. |
| Exited | **`EXIT`** | `#64748b` (Slate) | Rank has finished (`MPI_Finalize` or process exit). |
| Idle | **`IDLE`** | `#7f8c8d` (Gray) | Configured rank slot before launch. |

> [!TIP]
> **Extending with Custom Plugins:** Overlay custom per-rank status badges (`gl.dbg.set_rank_badge`) directly onto `ServerRackView` cards from Lua or C++23 plugins. See the [Lua `gl.*` API Reference](Plugin-Lua-API) and [C++23 Plugin Guide](Plugin-CPP23-API).
