# Caliper Profiler Widgets (`src/ui/widgets/caliper/`)

Pure-`QPainter` visualization widgets and model for LLNL Caliper and generic plugin profile datasets.

## Contents

- `CaliperProfileModel.hpp`, `CaliperProfileModel.cpp`: In-memory model for hierarchical regions, timestamps, metadata, and multi-run comparisons.
- `CaliperProfilerView.hpp`, `CaliperProfilerView.cpp`: Composite dock view combining Flamegraph, Timeline, Compare, and Region Inspector tabs.
- `CaliperFlamegraphWidget.hpp`, `CaliperFlamegraphWidget.cpp`: Interactive keyboard-navigable Flamegraph/Icicle canvas with search and delta coloring.
- `CaliperTimelineWidget.hpp`, `CaliperTimelineWidget.cpp`: Collapsible swimlane timeline view for timestamped event traces.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:caliper_preset_tests //:caliper_report_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(caliper_preset_tests|caliper_report_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir caliper_preset_tests caliper_report_tests --print-errorlogs`
