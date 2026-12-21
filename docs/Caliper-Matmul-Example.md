---
title: "Caliper Example: Matrix Multiplication"
description: End-to-end C++ matrix multiplication example instrumented with LLNL Caliper, built with CMake or g++, profiled in GridLock Execution Center, and inspected with cali-query.
---

# Caliper Example: Matrix Multiplication

This walkthrough instruments a small C++ matrix multiplication program (`N = 512`) with LLNL Caliper so you can compare the runtime of a naive `i-j-k` loop order against a cache-friendly `i-k-j` loop order, capture a `.cali` profile from GridLock's Execution Center, and inspect the results with `cali-query`.

## 1. Instrumented C++ Source (`matmul_cali.cpp`)

The example uses three Caliper annotation styles:

- `CALI_CXX_MARK_FUNCTION` for whole-function regions (`init_matrices`, `matmul_naive`, `matmul_ikj`, and `main`)
- `CALI_CXX_MARK_SCOPE("setup")` for a lexical RAII scope
- `CALI_MARK_BEGIN` / `CALI_MARK_END` for explicit manual regions (`compute_naive` and `compute_ikj`)

```cpp
#include <caliper/cali.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <vector>

namespace {

constexpr std::size_t kN = 512;

void init_matrices(std::vector<double>& a,
                   std::vector<double>& b,
                   std::vector<double>& c) {
    CALI_CXX_MARK_FUNCTION;
    for (std::size_t i = 0; i < kN; ++i) {
        for (std::size_t j = 0; j < kN; ++j) {
            a[i * kN + j] = static_cast<double>((i + j) % 13) * 0.25;
            b[i * kN + j] = static_cast<double>((i * 3 + j) % 17) * 0.125;
            c[i * kN + j] = 0.0;
        }
    }
}

void matmul_naive(const std::vector<double>& a,
                  const std::vector<double>& b,
                  std::vector<double>& c) {
    CALI_CXX_MARK_FUNCTION;
    for (std::size_t i = 0; i < kN; ++i) {
        for (std::size_t j = 0; j < kN; ++j) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kN; ++k) {
                sum += a[i * kN + k] * b[k * kN + j];
            }
            c[i * kN + j] = sum;
        }
    }
}

void matmul_ikj(const std::vector<double>& a,
                const std::vector<double>& b,
                std::vector<double>& c) {
    CALI_CXX_MARK_FUNCTION;
    std::fill(c.begin(), c.end(), 0.0);
    for (std::size_t i = 0; i < kN; ++i) {
        for (std::size_t k = 0; k < kN; ++k) {
            const double aik = a[i * kN + k];
            for (std::size_t j = 0; j < kN; ++j) {
                c[i * kN + j] += aik * b[k * kN + j];
            }
        }
    }
}

}  // namespace

int main() {
    CALI_CXX_MARK_FUNCTION;

    std::vector<double> a(kN * kN);
    std::vector<double> b(kN * kN);
    std::vector<double> c_naive(kN * kN);
    std::vector<double> c_ikj(kN * kN);

    {
        CALI_CXX_MARK_SCOPE("setup");
        init_matrices(a, b, c_naive);
    }

    CALI_MARK_BEGIN("compute_naive");
    matmul_naive(a, b, c_naive);
    CALI_MARK_END("compute_naive");

    CALI_MARK_BEGIN("compute_ikj");
    matmul_ikj(a, b, c_ikj);
    CALI_MARK_END("compute_ikj");

    double max_diff = 0.0;
    for (std::size_t idx = 0; idx < kN * kN; ++idx) {
        max_diff = std::max(max_diff, std::abs(c_naive[idx] - c_ikj[idx]));
    }
    std::cout << "N=" << kN << " max_diff=" << max_diff << "\n";
    return 0;
}
```

---

## 2. Build Instructions

### Option A: CMake

Create a `CMakeLists.txt` alongside `matmul_cali.cpp`:

```cmake
cmake_minimum_required(VERSION 3.16)
project(matmul_cali LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(caliper REQUIRED)

add_executable(matmul_cali matmul_cali.cpp)
target_compile_options(matmul_cali PRIVATE -O3)
target_link_libraries(matmul_cali PRIVATE caliper)
```

Configure and build:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Option B: Direct `g++`

```bash
g++ -O3 -std=c++17 matmul_cali.cpp -lcaliper -o matmul_cali
```

---

## 3. Run & Capture a `.cali` Profile

### From the Command Line

Use `./build/matmul_cali` if you built with CMake (Option A), or `./matmul_cali` if you compiled directly with `g++` (Option B):

```bash
# Direct g++ output shown below (substitute ./build/matmul_cali for CMake):
# Print a human-readable runtime report to stdout
CALI_CONFIG=runtime-report ./matmul_cali

# Write a Caliper profile file directly
CALI_CONFIG="runtime-profile(output=matmul.cali)" ./matmul_cali

# Print a runtime report AND write a Spot/Caliper file
CALI_CONFIG="runtime-report,spot(output=matmul.cali)" ./matmul_cali
```

### From GridLock Execution Center

1. Open **Execution Center** and set the target executable to `./build/matmul_cali` (CMake) or `./matmul_cali` (direct `g++`).
2. In the left sidebar under **PROFILING -> Caliper Profiler**, select **`runtime-report`** (or **`runtime-profile`**).
3. Enter `matmul.cali` in the optional `.cali` output path field (GridLock appends `spot(output=matmul.cali)` automatically).
4. Launch the target.

---

## 4. Inspect the Results

### In GridLock

- In **Project / File Explorer**, right-click `matmul.cali` and choose **Open in Caliper Report (cali-query)** (or double-click the file).
- Alternatively, open **Tools -> Open Caliper Report (.cali)...** and select `matmul.cali`.
- Use the filter box in **Caliper Report** to focus on `compute_naive` or `compute_ikj`, or right-click any row to copy the region path or filter by region.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-report-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-report-light.png">
  <img alt="Caliper Report dock comparing matmul_naive and matmul_ikj timings" src="screenshots/caliper-report-dark.png">
</picture>

*Caliper Report comparing `matmul_naive` against `matmul_ikj` from a real `matmul.cali` capture (reuses the same `matmul.cali` capture as [LLNL Caliper Integration](Caliper-Integration)).*

Switch to the **Timeline & Flamegraph** tab to visualize the call-path hierarchy, inspect `event-trace` swimlanes, or click **Add Compare...** to compare `-O2` against `-O0` builds side by side:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/caliper-flamegraph-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/caliper-flamegraph-light.png">
  <img alt="Caliper Flamegraph showing matmul_naive and matmul_ikj inclusive percentages" src="screenshots/caliper-flamegraph-dark.png">
</picture>

*Interactive Flamegraph highlighting the share of total runtime spent in `matmul_naive` versus `matmul_ikj`.*

### From the Terminal

```bash
# Formatted tree/table summary
cali-query -t matmul.cali

# Custom CalQL inclusive duration table
cali-query -q "SELECT *,sum(time.inclusive.duration) FORMAT table" matmul.cali
```

### Interpreting the Regions

In the resulting table, `compute_naive` (`matmul_naive`) typically takes noticeably longer than `compute_ikj` (`matmul_ikj`) for the same `N = 512` workload:

- **`matmul_naive` (`i-j-k`):** The inner `k` loop traverses `b[k * kN + j]` with a stride of `kN` doubles (`4096` bytes per step), causing frequent L1/L2 cache misses.
- **`matmul_ikj` (`i-k-j`):** The inner `j` loop streams sequentially through both `c[i * kN + j]` and `b[k * kN + j]` with unit stride, improving spatial locality and enabling auto-vectorization.

See [LLNL Caliper Integration](Caliper-Integration) for all Execution Center presets and viewer options.
