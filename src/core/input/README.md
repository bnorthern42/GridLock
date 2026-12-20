# Core Input Primitives (`src/core/input/`)

UI-independent key-chord trie matching data structures shared by keyboard dispatchers and Lua/plugin keymaps.

## Contents

- `KeyChordTrie.hpp`, `KeyChordTrie.cpp`: Prefix trie for registering, resolving, and detecting conflicts in multi-stroke key sequences.
