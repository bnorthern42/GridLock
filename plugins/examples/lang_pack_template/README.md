# Pure-C99 Language-Pack Starter Plugin (`plugins/examples/lang_pack_template/`)

Complete, copy-and-adapt **pure-C99** GridLock ABI v2.2 (`0x00020002u`) starter plugin (`liblang_pack_template.so`) with zero C++, Qt, or internal GridLock headers.

It demonstrates every ABI v2.2 language-pack hook using a synthetic `.toy` language (`ToyLang`) and `Toyfile` manifest:

1. **Language Metadata** (`host->ide->register_language_metadata`): language ID `"toy"`, display name `"ToyLang"`, `.toy` / `Toyfile`, `//` and `/* ... */` comments, indent hints, and bracket pairs.
2. **Syntax Highlight & Folding** (`host->lang->register_highlight_provider`): keywords, strings, comments, and `{ ... }` folds.
3. **Document Outline** (`host->lang->register_outline_provider`): `fn <name>` function symbols.
4. **Refactoring** (`host->ide->register_refactor_provider`): declarative `input_spec`, `canonical_intent_utf8`, and validated byte-offset `RefactorPlan` edits.
5. **LSP Server Profile** (`host->ide->register_lsp_server_profile`): declarative stdio `toy-lsp --stdio` profile gated by `requires_workspace_trust = true`.
6. **Code Formatter** (`host->ide->register_formatter`): safe in-process UTF-8 trailing-whitespace trimmer.
7. **File-Tree Icon** (`host->ide->register_file_icon`): compact `"TOY"` ASCII badge with theme-mapped color roles.
8. **Build-System Provider** (`host->ide->register_build_provider`): `Toyfile` detection and argv-only `toyc build|clean|test` commands.
9. **Diagnostic Parser** (`host->ide->register_diagnostic_parser`): parses `src/main.toy:12:5: error[E01]: bad token` into structured diagnostics with host-enforced path containment.
10. **Clean Teardown** (`shutdown`): unregisters all handles and releases tracked host memory before `dlclose()`.

## Standalone Build (Strict C99)

From the GridLock repository root:

```bash
cc -std=c99 -Wall -Wextra -Wpedantic -Werror -shared -fPIC \
   -Iinclude plugins/examples/lang_pack_template/lang_pack_template.c \
   -o liblang_pack_template.so
```

GridLock also builds this target automatically via Bazel (`//:liblang_pack_template.so`), CMake (`lang_pack_template`), and Meson (`plugins/examples/meson.build`).
