# Workstation Proxy Style (`src/ui/style/`)

Custom `QProxyStyle` rendering HiDPI vector widget primitives across all dark and light themes.

## Contents

- `WorkstationProxyStyle.hpp`, `WorkstationProxyStyle.cpp`:
  - Renders anti-aliased `15x15` `QPainterPath` checkboxes (`border-radius: 3.5px`, neutral unchecked border, hover highlight, `2px` `:focus` accent ring, checked checkmark, indeterminate dash, and `0.5` disabled contrast) and circular radio buttons (`6px` centered inner dot), independent of `Qt6::Svg`.
