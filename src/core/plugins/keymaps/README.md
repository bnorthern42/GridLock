# Modal Keymap Trie & Command Registry (`src/core/plugins/keymaps/`)

## 1. Purpose & C99 Sub-Table Mapping
Implements `gridlock_keymap_api_t` (`host->keymap`): named command registration/invocation (`register_command`, `unregister_command`, `invoke_command`), Emacs (`C-c m r`) and Vim (`<leader>mr`) multi-key chord bindings (`set_keymap`, `del_keymap`, `set_leader_key`), and modal editor state (`get_editor_mode`, `set_editor_mode`).

## 2. Contents & Key Classes
- `CommandRegistry.hpp`, `CommandRegistry.cpp`:
  - `CommandRegistry` (`QObject`, overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Thread-safe `QVector<RegisteredPluginCommand>` catalog shared with `CommandPaletteDialog`.
- `KeymapTrieEngine.hpp`, `KeymapTrieEngine.cpp`, `KeymapTrieDispatch.cpp`:
  - `KeymapTrieEngine` (overrides `IPluginSubsystem::onPluginUnloading` and `clearAll`): Owns `std::array<TrieNode, GRIDLOCK_KEYMAP_MODE_COUNT>` where each `TrieNode` holds `std::map<KeyChord, std::unique_ptr<TrieNode>>` prefix edges and `std::map<uint64_t, KeymapLeafBinding>` global/buffer-local leaves; `KeymapTrieEngine.cpp` handles chord parsing and binding/group registration/pruning while `KeymapTrieDispatch.cpp` handles prefix-trie dispatch, mode transitions, and C99 vtable callbacks.

## 3. Thread-Affinity & Lifecycle Guarantees
Protects command and trie structures with `std::mutex`. Partial chord prefixes return `PendingPrefix` without firing single-key actions prematurely; switching modes resets `m_pendingPrefix` cleanly and dispatches `ModeChanged`. `onPluginUnloading()` recursively prunes owned leaves/branches and unregisters owned commands.

## 4. Integration Boundary
Intercepted in `SourceCodeView::keyPressEvent()` prior to default editor key handling and surfaced in `CommandPaletteDialog::populateFromMainWindow()` and `Tools -> Plugins`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests //:test_what_key_and_previews --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|test_what_key_and_previews)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests test_what_key_and_previews --print-errorlogs`
