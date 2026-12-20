# UI Input Dispatch (`src/ui/input/`)

Qt widget-layer multi-stroke key chord dispatcher connecting keyboard events to `KeyChordTrie`.

## Contents

- `KeyChordDispatcher.hpp`, `KeyChordDispatcher.cpp`: Intercepts key sequences, handles mode isolation and timeouts, and triggers WhatKey hints or mapped commands.
