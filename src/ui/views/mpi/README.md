# MPI Cluster Rank Views (`src/ui/views/mpi/`)

Visual cluster rank status views for multi-rank MPI debugging sessions.

## Contents

- `ServerRackView.hpp`, `ServerRackView.cpp`, `ServerRackViewRendering.cpp`: MPI rank hardware blade rack widget split across rank state/filtering/selection/context menus (`ServerRackView.cpp`) and custom blade delegate painting, badge styling, and collective/topology overlays (`ServerRackViewRendering.cpp`).
