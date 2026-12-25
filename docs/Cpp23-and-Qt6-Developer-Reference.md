# C++23 Concepts & Qt 6 Developer Reference

Focused engineering handbook for contributors working on **GridLock** (`src/` and `tests/`). GridLock is built in **ISO C++23** (`-Wall -Wextra -Wpedantic`) on a pure **Qt 6 Widgets** desktop stack (no QML or Qt Quick), with a strict **C99** binary plugin boundary (`include/gridlock/plugin_*.h`).

> **Related Contributor Guides:** [Developer Architecture and Testing](Developer-Architecture-and-Testing) · [C++23 Plugin Guide](Plugin-CPP23-API) · [C99 Plugin ABI v2.1](Plugin-C99-ABI) · [C++ (C++17/20/23) Language Reference](reference/CPP.md) · [C (C11/17/23) Language Reference](reference/C.md)

---

## Part 1: C++23 Concepts & Idioms in GridLock

### 1. Vocabulary & Non-Owning Views (`std::span`, `std::string_view`, `std::optional`, `std::expected`)

Prefer non-owning views at function boundaries so callers can pass `std::vector`, `std::array`, stack buffers, or sub-slices without heap copies, and prefer explicit value-semantic return types over boolean out-parameters.

| Type (`Header`) | GridLock Convention | Lifetime & Safety Rule |
| :--- | :--- | :--- |
| `std::span<const T>` / `std::span<T>` (`<span>`) | Accept contiguous read-only or mutable slices instead of `const std::vector<T>&` or raw `(const T* ptr, std::size_t len)` pairs. | Never persist a `std::span` beyond the storage lifetime or across a `std::vector` reallocation. |
| `std::string_view` (`<string_view>`) | Use for non-owning UTF-8 / ASCII token parsing (GDB/MI records, DWARF names, TOML keys). | **Never store a `std::string_view` pointing into a temporary `QString::toUtf8()` or `QByteArray`!** Bind the owning `const QByteArray utf8 = s.toUtf8();` to a named local first, and never assume NUL termination when calling C APIs. |
| `std::optional<T>` (`<optional>`) | Initialize every `std::optional` explicitly (`= std::nullopt`) and chain fallible steps with C++23 `.and_then()`, `.transform()`, and `.or_else()`. | Guard access with `if (opt.has_value())` / `if (opt)` or `.value_or(...)`; never dereference `*opt` unconditionally. |
| `std::expected<T, E>` (`<expected>`) | Return typed error diagnostics from fallible parsers, file loaders, and ABI wrappers instead of `bool parse(..., T* out, QString* err)`. | Mark functions `[[nodiscard]]` so callers cannot silently ignore failed loads or parse errors. |

```cpp
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <QByteArray>
#include <QString>

enum class ParseError : std::uint8_t { Empty, InvalidPrefix, Overflow };

// 1. Safe QString -> std::string_view handoff (keep owning QByteArray alive for the full view scope):
[[nodiscard]] std::expected<std::uint64_t, ParseError> parseHexAddress(std::string_view token) noexcept;

[[nodiscard]] std::expected<std::uint64_t, ParseError> parseAddressField(const QString& input) {
    const QByteArray utf8 = input.trimmed().toUtf8(); // Owns bytes across the call below
    return parseHexAddress(std::string_view{utf8.constData(), static_cast<std::size_t>(utf8.size())});
}

// 2. Explicit std::optional initialization + C++23 monadic pipeline:
struct SymbolHit {
    std::string name;
    std::uint64_t address = 0;
};

[[nodiscard]] std::optional<SymbolHit> lookupSymbol(std::string_view query);

[[nodiscard]] std::uint64_t resolveAddressOrDefault(std::string_view query, std::uint64_t fallback) {
    std::optional<SymbolHit> hit = std::nullopt;
    hit = lookupSymbol(query);
    return hit
        .transform([](const SymbolHit& sym) { return sym.address; })
        .value_or(fallback);
}

// 3. Contiguous buffer processing via std::span (works with vector, array, or sub-slices):
[[nodiscard]] double sumSlice(std::span<const double> values) noexcept {
    double acc = 0.0;
    for (const double v : values) acc += v;
    return acc;
}
```

---

### 2. Scoped Enums, Option Structs & `std::to_underlying` (`enum class`)

Multi-boolean parameter lists (`refresh(true, false, true)`) are unreadable at call sites and error-prone during refactors. Replace them with scoped **`enum class`** types and **designated-initializer option structs** (C++20/23), converting enum values cleanly with C++23 **`std::to_underlying(e)`** (`<utility>`) when writing bitmasks, TOML integers, or C99 ABI payloads.

```cpp
#include <cstdint>
#include <utility>

enum class SuspendScope : std::uint8_t {
    ActiveRankOnly = 0,
    AllRanks       = 1,
    CustomSubset   = 2,
};

struct BreakpointInsertOptions {
    SuspendScope scope   = SuspendScope::AllRanks;
    bool         pending = true;
    bool         temporary = false;
    bool         includeHidden = false;
};

// Self-documenting call site using designated initializers:
// insertBreakpoint("solver.cpp", 42, BreakpointInsertOptions{.scope = SuspendScope::ActiveRankOnly, .pending = true});

// Zero-boilerplate conversion to the underlying integer type for TOML / C99 ABI / QSettings:
[[nodiscard]] constexpr std::uint8_t serializeScope(SuspendScope scope) noexcept {
    return std::to_underlying(scope);
}
```

---

### 3. Modern C++23 Language Ergonomics

| C++23 Feature | Rationale in GridLock | Copy-Paste Pattern |
| :--- | :--- | :--- |
| **Explicit Object Parameters (`deducing this`)** | Eliminates duplicate `const` / non-`const` getter overloads and enables zero-allocation recursive lambdas (no `std::function` heap indirection during AST/variable-tree walks). | `auto walk = [](this auto&& self, const Node* n) -> void { ... self(child); };` |
| **`if consteval`** | Selects compile-time constant evaluation vs. SIMD/runtime fast paths inside `constexpr` utilities without deprecated `std::is_constant_evaluated()`. | `if consteval { return scalarHash(sv); } else { return fastHash(sv); }` |
| **`static operator()`** | Allows stateless comparators, hashers, and visitors to compile without passing an unused `this` pointer in registers. | `struct CaseInsensitiveLess { static bool operator()(std::string_view a, std::string_view b) noexcept; };` |
| **`uz` / `z` Integer Suffixes** | Produces exact `std::size_t` (`0uz`) and `std::ptrdiff_t` (`0z`) types, preventing `-Wsign-compare` warnings in indexed loops without verbose casts. | `for (auto i = 0uz; i < rows.size(); ++i)` |
| **`std::unreachable()` (`<utility>`) & `[[assume(...)]]`** | Documents and optimizes exhaustive `switch` statements over `enum class` values or proven invariants (never place `std::unreachable()` on untrusted input paths!). | `default: std::unreachable();` |

```cpp
#include <cstddef>
#include <utility>
#include <vector>

// 1. Deducing `this`: single method serves both const and mutable callers:
class RankBufferTable {
public:
    template <typename Self>
    [[nodiscard]] auto&& at(this Self&& self, std::size_t rank) {
        return std::forward_like<Self>(self.m_buffers.at(rank));
    }
private:
    std::vector<std::vector<double>> m_buffers;
};

// 2. Allocation-free recursive lambda with deducing `this` + `uz` index literal:
struct TreeItem {
    std::vector<TreeItem> children;
};

[[nodiscard]] std::size_t countNodes(const TreeItem& root) noexcept {
    const auto dfs = [](this auto&& self, const TreeItem& node) noexcept -> std::size_t {
        std::size_t total = 1uz;
        for (auto i = 0uz; i < node.children.size(); ++i) {
            total += self(node.children[i]);
        }
        return total;
    };
    return dfs(root);
}

// 3. Stateless comparator with C++23 `static operator()`:
struct RankAscending {
    static constexpr bool operator()(int lhs, int rhs) noexcept { return lhs < rhs; }
};
```

---

### 4. Ranges, Algorithms, Qt Implicit Sharing (`std::as_const`) & Macro-Safe Bounds

1. **Prefer `std::ranges` Algorithms & Lazy Views (`<ranges>`, `<algorithm>`):**
   * Use `std::ranges::sort`, `std::ranges::contains`, `std::ranges::any_of`, and composable `std::views::filter` / `std::views::transform` pipelines instead of manual iterator pairs (`v.begin(), v.end()`).
   * For associative containers (`std::unordered_map`, `std::map`, `std::set`), prefer `.contains(key)` (C++20) over `.find(key) != .end()`.
2. **Prevent Accidental Qt Container Detaches with `std::as_const(...)`:**
   * Qt containers (`QList`, `QVector`, `QHash`, `QSet`, `QMap`) use copy-on-write **implicit sharing**. Iterating a non-`const` Qt container in a range-based `for` calls non-`const` `begin()`/`end()`, triggering a deep copy (`detach()`) if the reference count is `> 1`.
   * **Rule:** Always wrap non-`const` Qt containers in **`std::as_const(...)`** inside read-only range-`for` loops.
3. **Macro-Safe Numeric Bounds:**
   * Always parenthesize **`(std::min)(a, b)`**, **`(std::max)(a, b)`**, and **`(std::numeric_limits<T>::max)()`** so headers that define `min`/`max` function-like macros (such as X11 or Windows headers) never break compilation.

```cpp
#include <algorithm>
#include <limits>
#include <ranges>
#include <utility>
#include <vector>
#include <QList>
#include <QString>

void filterAndClamp(QList<QString>& names, std::vector<int>& ranks, int maxRank) {
    // Wrap non-const QList in std::as_const() so range-for calls constBegin()/constEnd() (zero detach):
    for (const QString& name : std::as_const(names)) {
        if (name.isEmpty()) continue;
    }

    // Ranges sort + projection / contains:
    std::ranges::sort(ranks);
    const bool hasRoot = std::ranges::contains(ranks, 0);
    (void)hasRoot;

    // Parenthesized min/max/numeric_limits immune to macro expansion:
    for (int& r : ranks) {
        r = (std::min)((std::max)(r, 0), maxRank);
    }
    constexpr int kSentinel = (std::numeric_limits<int>::max)();
    (void)kSentinel;
}
```

---

### 5. RAII, Deterministic Lifetimes, Concurrency & the C99 Plugin ABI Boundary

* **Single Ownership (`std::unique_ptr`) & Scope Guards (`QScopeGuard`):** Use `std::unique_ptr<T>` for non-`QObject` heap ownership (and Qt parent-child ownership for `QObject` trees-never mix `std::unique_ptr` with a parented `QObject`!). Use `qScopeGuard([&] { ... })` (`<QScopeGuard>`) for deterministic state restoration in tests and exception-safe cleanup.
* **Cooperative Cancellation (`std::jthread` + `std::stop_token`):** For dedicated non-Qt background workers (for example, FIFO/stream readers), prefer `std::jthread` over `std::thread` so destruction automatically calls `request_stop()` and `join()` without risking `std::terminate()`.
* **Strongly Typed Durations (`std::chrono` + `QDeadlineTimer`):** Express timeouts with `std::chrono::milliseconds` / `std::chrono::seconds` (`using namespace std::chrono_literals;`, e.g., `250ms`, `5s`) and track elapsed budgets with `QDeadlineTimer` rather than raw `int timeoutMs` parameters.
* **Respect the Frozen C99 Plugin ABI Boundary (`include/gridlock/plugin_*.h`):**
  * **All C++23 code lives strictly inside `src/`, `tests/`, and out-of-tree C++23 plugins (`examples/plugins/`).**
  * Headers under `include/gridlock/` are binary-compatible **C99/C11** (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020001u`, `MAJOR == 2`, `MINOR == 1`) with zero C++ standard library, Qt 6, or Lua dependencies. Never reorder, remove, or alter existing function pointers in `plugin_*.h`, and always catch all exceptions (`noexcept` firewall) before returning across `extern "C"` callbacks (see [C++23 Plugin Guide](Plugin-CPP23-API)).

---

## Part 2: Qt 6 Architecture & Reference Guide for GridLock

GridLock is a **pure Qt 6 Widgets** desktop application (zero QML or Qt Quick). `meson.build` links `Qt6::Core`, `Qt6::Widgets`, `Qt6::Gui`, `Qt6::Network`, and `Qt6::Concurrent` unconditionally, with optional `Qt6::Svg` (`-Dsvg`), `Qt6::Sql` (`-Dsql` for Zeal `.docset` indexing), and `Qt6::Test` for headless testing.

### 1. Core Qt 6 Modules Used in GridLock

| Module | Official Qt 6 Docs | Primary Classes & Usage in GridLock |
| :--- | :--- | :--- |
| **`Qt6::Core`** | [Qt Core Documentation](https://doc.qt.io/qt-6/qtcore-index.html) | Meta-Object System (`Q_OBJECT`, `Q_INVOKABLE`), Signals & Slots (`Qt::UniqueConnection`, `Qt::QueuedConnection`), Object Trees & `QPointer<T>`, `QString` / `QStringView` / `QUtf8StringView`, `QProcess` (async GDB/LLDB/Slurm/`man` workers), `QDeadlineTimer`, `QSettings`, `QScopeGuard`. |
| **`Qt6::Widgets`** | [Qt Widgets Documentation](https://doc.qt.io/qt-6/qtwidgets-index.html) | `QMainWindow`, `QDockWidget`, `QSplitter`, `QScrollArea`, `QDialogButtonBox`, Box/Grid/Form Layouts, `QStyle` / `QProxyStyle`, Model/View (`QAbstractItemModel`, `QTreeView`, `QTableView`), `QGraphicsView` / `QGraphicsScene` (`PointerGraphDialog`, 2D CFG), and custom `QPainter` canvases (`EditorViewport`, `ServerRackView`, `ArrayPlotCanvas`, `MemoryProfilerWidget`, `AddressSpaceNavBar`). |
| **`Qt6::Concurrent`** | [Qt Concurrent Documentation](https://doc.qt.io/qt-6/qtconcurrent-index.html) | `QtConcurrent::run()`, `QFuture<T>`, and `QFutureWatcher<T>` paired with monotonic generation counters for off-thread `/proc` scanning, DWARF struct analysis, workspace find/replace, and package-manager indexing. |
| **`Qt6::Test`** | [Qt Test Documentation](https://doc.qt.io/qt-6/qttest-index.html) | `QTest`, `QSignalSpy`, `QTRY_VERIFY` / `QTRY_COMPARE`, and offscreen headless execution under `QT_QPA_PLATFORM=offscreen` (`63` Meson test suites). |
| **`Qt6::Gui` / `Network` / `Svg` / `Sql`** | [Qt 6 All Modules](https://doc.qt.io/qt-6/qtmodules.html) | `QPainter`, `QTextLayout` (custom `PieceTable` editor rendering), `QFontMetrics`, `QPalette`, `QScreen`; `QTcpSocket` (remote targets); optional `QSvgRenderer` (vector icons) and `QSqlDatabase` (`docSet.dsidx` offline manuals). |

---

### 2. Ownership: Object Trees vs. `QPointer<T>` & `deleteLater()`

1. **Parent-Child Object Trees:** When a `QObject` / `QWidget` is constructed with a parent (`new QPushButton(tr("Inspect"), this)`), the parent owns it and destroys it automatically in `~QObject()`. Do **not** wrap parented `QObject`s in `std::unique_ptr` (double-free on teardown).
2. **Never `delete` Synchronously Inside a Self-Emitted Slot:** Deleting an object while its own signal is still dispatching causes a deterministic use-after-free. Always call **`obj->deleteLater()`** when tearing down a `QObject` from a connected slot.
3. **Guard Deferred, Async & Nested-Event-Loop Callbacks with `QPointer<T>`:**
   * Any lambda posted via `QTimer::singleShot`, `QMetaObject::invokeMethod`, or `QFutureWatcher::finished` that outlives its receiver-or code running immediately after a nested event loop (`QMenu::exec()`, `QDialog::exec()`, `QMessageBox::warning()`)-**must** check a `QPointer<Self>` guard before touching `this` or child widgets.
4. **Prevent Duplicate Connections:** When re-binding reusable widgets or coordinators across sessions, use `Qt::UniqueConnection` (or disconnect the stored `QMetaObject::Connection` handle) and prefer compile-time checked functor/PMF syntax (`connect(btn, &QPushButton::clicked, this, &MyWidget::onClicked)`).

```cpp
#include <QMenu>
#include <QPointer>

void showContextMenuSafely(QWidget* owner, const QPoint& globalPos) {
    QPointer<QWidget> guard(owner);
    QMenu menu(owner);
    QAction* inspectAct = menu.addAction(QObject::tr("Inspect in Memory View"));

    // Nested event loop: `owner` could be closed/destroyed while the menu is open!
    QAction* chosen = menu.exec(globalPos);
    if (!guard || chosen != inspectAct) return;
    // Safe to dereference `guard` here.
}
```

---

### 3. GUI-Thread Affinity & Off-Thread `QtConcurrent::run` Pattern

Qt Widgets, `QPixmap`, `QTextDocument`, and `QSqlDatabase` connections have strict **GUI-thread affinity**: touching any of them from a `QtConcurrent::run` worker thread causes data races, X11/Wayland crashes, or SQLite corruption.

**GridLock Standard Off-Thread Pattern:**
1. Capture only **plain value copies** (`QString`, `std::uint64_t`, `QByteArray`) into the `QtConcurrent::run` lambda.
2. Increment a **`std::uint64_t m_requestGen`** counter before launching each scan.
3. Return a plain value result struct (`std::vector<Row>` / `QVector<Entry>`).
4. Handle completion on the GUI thread via **`QFutureWatcher<Result>`** (parented to `this` so destruction cancels/disconnects cleanly) and discard stale completions whenever `gen != m_requestGen`.

```cpp
#include <QFutureWatcher>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <cstdint>
#include <vector>

struct ProcEntry {
    int pid = 0;
    QString command;
};

class AsyncProcessScanner : public QObject {
    Q_OBJECT
public:
    explicit AsyncProcessScanner(QObject* parent = nullptr)
        : QObject(parent), m_watcher(new QFutureWatcher<std::vector<ProcEntry>>(this)) {
        connect(m_watcher, &QFutureWatcher<std::vector<ProcEntry>>::finished, this, [this]() {
            if (m_activeGen != m_dispatchedGen) return; // Stale result superseded by newer scan
            applyResultsOnGuiThread(m_watcher->result());
        });
    }

    void startScan(const QString& filterText) {
        const std::uint64_t gen = ++m_activeGen;
        m_dispatchedGen = gen;
        // Worker computes plain value structs only - zero QWidget/QPixmap/QSqlDatabase access!
        m_watcher->setFuture(QtConcurrent::run([filterText]() -> std::vector<ProcEntry> {
            std::vector<ProcEntry> out;
            // ... scan /proc off the GUI thread ...
            (void)filterText;
            return out;
        }));
    }

private:
    void applyResultsOnGuiThread(const std::vector<ProcEntry>& rows);

    QFutureWatcher<std::vector<ProcEntry>>* m_watcher = nullptr;
    std::uint64_t m_activeGen = 0;
    std::uint64_t m_dispatchedGen = 0;
};
```

For cross-thread notifications from non-Qt threads (such as POSIX FIFO/pipe readers or `std::jthread` workers), marshal back to the GUI thread with:

```cpp
QMetaObject::invokeMethod(receiver, [guard = QPointer(receiver), payload = std::move(data)]() {
    if (!guard) return;
    guard->handlePayload(payload);
}, Qt::QueuedConnection);
```

---

### 4. DPI-Scaled Geometry, Screen Clamping & WCAG Theme Polarity

GridLock supports **21** selectable catalog dark and light themes (**28** total built-in descriptors, including High-Contrast Dark/Light) and arbitrary HiDPI scaling (`100%`-`200%`) plus user-configured UI/code font sizes:

* **No Hardcoded Pixel Heights/Widths on Text Controls:** Never lock buttons, combo boxes, table rows, or toolbars to fixed pixel heights like `setFixedHeight(22)`. Compute minimum control and row heights dynamically from **`QFontMetrics(ThemeManager::uiFont()).height() + 6`** (or `ThemeManager::codeFont()` for monospace views) inside `reloadStyle()`.
* **Clamp Dialog Geometry to Available Screen Space:** Bound initial/minimum dialog dimensions against `screen()->availableGeometry()` (leaving margin for OS panels/taskbars) and wrap tall multi-section forms in `QScrollArea(widgetResizable = true)` between a pinned header and `QDialogButtonBox` footer so **OK / Cancel** never clip off `720p` or `150%`-scaled `1080p` displays.
* **Live Theme Polarity & WCAG AA Contrast (`>= 4.5:1`):**
  * Never hardcode dark hex colors (`#1e222a`, `#ffffff`) inside `paintEvent()` or inline `setStyleSheet()` calls. Pull semantic tokens from **`ThemeManager::activePalette()`** (`canvasHex`, `surfaceHex`, `headerHex`, `altRowHex`, `borderHex`, `textHex`, `mutedTextHex`, `accentHex`, `accentTextHex`, `errorHex`, `warningHex`, `successHex`, `infoHex`).
  * Connect views and persistent dialogs to `ThemeManager::themeModeChanged` (or expose `Q_INVOKABLE void reloadStyle()`) so live dark/light switching refreshes custom `QPainter` canvases, `QTextBrowser` HTML, and QSS immediately without restarting.
  * Keep every `paintEvent` self-contained: reset `QPen` and `QBrush` explicitly at the top of drawing loops so state never leaks between iterations.

---

### 5. Include Ordering, File-Length Budgets & Headless Testing

* **Include Ordering:** Keep include blocks consistent and self-contained:
  1. Corresponding own header (`"MyWidget.hpp"`)
  2. Project headers (`"core/managers/ThemeManager.hpp"`)
  3. Qt headers (`<QComboBox>`, `<QFontMetrics>`, `<QPointer>`)
  4. C++ standard library headers (`<algorithm>`, `<cstdint>`, `<span>`, `<utility>`)
* **File-Length Ceiling:** Every `.h`, `.hpp`, `.c`, and `.cpp` file under `include/`, `src/`, `plugins/`, and `tests/` must remain strictly **under 950 lines** (per `agent.md` and `AGENTS.md`). Split cohesive helpers into dedicated translation units and register them in all three build systems (`bazel/*.bzl`, `CMakeLists.txt`, and `meson.build`) before approaching that limit.
* **Headless Offscreen Testing (`QT_QPA_PLATFORM=offscreen`):**
  * Primary CI, release packaging (`.github/workflows/release.yml`), and agent verification uses **Bazel** (**113** `cc_test` targets): `bazel build //... && QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors` (use `bazel query 'kind("cc_test", //...)'` to list targets). CMake (`QT_QPA_PLATFORM=offscreen ctest --test-dir build-cmake --output-on-failure`, **123** CTest targets) and Meson (`QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`, **122** test targets) include the additional CMake/Meson-only suites.
  * Isolate test config/settings via `QTemporaryDir` + `GRIDLOCK_TEST_CONFIG_DIR` (never mutate `~/.config/gridlock`), use `QSignalSpy` + `QTRY_VERIFY` instead of fixed `QTest::qWait` sleeps for async `QFutureWatcher` / `QProcess` completions, and test substantive multi-component workflows rather than trivial static labels.

---

### 6. C99 Plugin ABI v2.1 MCP Bridge (`plugin_mcp_api.h`) & Reserved Slot Policy

* **ABI v2.1 (`0x00020001u`) & 12-Slot Reserved Vtable Policy:** `GRIDLOCK_PLUGIN_API_VERSION` is `0x00020001u` (`MAJOR == 2`, `MINOR == 1`). Host loaders accept any `MAJOR == 2` descriptor passing `struct_size` checks. `gridlock_host_api_t` (including `const gridlock_mcp_api_t* mcp` from `include/gridlock/plugin_mcp_api.h`), `gridlock_plugin_descriptor_t`, all nine sub-vtables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`, `mcp`), and both MCP spec structs (`gridlock_mcp_tool_spec_t`, `gridlock_mcp_resource_spec_t`) each carry `uint32_t struct_size` and `void* _reserved[12]` zero-initialized trailing pointer slots so future additions remain binary-compatible within ABI `v2.x`.
* **Unified `McpPluginBridge` (`src/core/mcp/McpPluginBridge.*`):** Owned by `PluginHostBridge` as an `IPluginSubsystem`, ensuring `unregisterAllForOwner()` runs automatically on every unload, disable, or hot-reload. Enforces `plugin.<plugin_id>.<name>` / `gridlock://plugin/<plugin_id>/<uri_suffix>` prefixing, `<= 32` tools/resources per plugin, `<= 256 KiB` output caps, read-only gating, and Qt main-thread callback execution (`Qt::BlockingQueuedConnection` when invoked off-thread).
* **Local Recompile & Reload:** `PluginManager::recompileAndReloadLocalPlugins()` (surfaced via **Preferences -> Plugins -> Reload / Recompile**) rebuilds local `.c` plugin sources into `.so` against GridLock's `include/` headers before reloading all C99 and Lua plugins after a GridLock update.

---

## Official Qt 6 & C++23 Reference Links

* [Qt 6 Official Documentation Home](https://doc.qt.io/qt-6/index.html)
* [Qt 6 Core (`Qt6::Core`)](https://doc.qt.io/qt-6/qtcore-index.html) - [Signals & Slots](https://doc.qt.io/qt-6/signalsandslots.html) · [Object Trees & Ownership](https://doc.qt.io/qt-6/objecttrees.html) · [Thread Support in Qt](https://doc.qt.io/qt-6/threads.html)
* [Qt 6 Widgets (`Qt6::Widgets`)](https://doc.qt.io/qt-6/qtwidgets-index.html) - [Layout Management](https://doc.qt.io/qt-6/layout.html) · [Model/View Programming](https://doc.qt.io/qt-6/model-view-programming.html) · [Graphics View Framework](https://doc.qt.io/qt-6/graphicsview.html)
* [Qt 6 Concurrent (`Qt6::Concurrent`)](https://doc.qt.io/qt-6/qtconcurrent-index.html) · [Qt 6 Test (`Qt6::Test`)](https://doc.qt.io/qt-6/qttest-index.html)
* [cppreference.com - ISO C++23 Language & Library Support](https://en.cppreference.com/w/cpp/23)

---

## Video References

* [Introduction to Qt Widgets (Part 01) - Hello World (KDAB)](https://www.youtube.com/watch?v=g7yijWiZTmI) - KDAB's authoritative Qt Widgets series covering `QObject` parent-child ownership, layouts, signals/slots, and desktop architecture.
* [C++ Programming Course – Beginner to Advanced (freeCodeCamp.org)](https://www.youtube.com/watch?v=8jLOx1hD3_o) - comprehensive C++20/modern C++ walkthrough covering memory ownership, templates, concepts, value categories, and STL idioms.
