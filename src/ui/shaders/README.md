# GPU Shaders (`src/ui/shaders/`)

GLSL vertex and fragment shaders (plus embedded `.inc` string literals) used by hardware-accelerated visualization widgets.

## Contents

- `heatmap.vert`, `heatmap.vert.inc`: Vertex shader for memory and rank heatmap overlays.
- `heatmap.frag`, `heatmap.frag.inc`: Fragment shader computing perceptually uniform colormap gradients.
