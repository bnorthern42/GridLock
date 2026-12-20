# OpenMP Inspector Widgets (`src/ui/widgets/openmp/`)

Interactive widgets for inspecting OpenMP teams, barriers, tasks, and dependency graphs.

## Contents

- `OpenMpInspectorTabs.cpp`: Tabbed sub-view builders (teams/barriers, ICV scopes, CPU/NUMA) for `OpenMpInspectorWidget`.
- `OpenMpTaskWidget.hpp`, `OpenMpTaskWidget.cpp`: Filterable OpenMP task table and interactive keyboard-navigable task dependency DAG canvas.
