# Test Harnesses & Packaging Checks (`tests/scripts/`)

Standalone helper scripts, sample MPI test targets, and Docker-based Slurm integration fixtures.

## Contents

- `mpi_pingpong.cpp`: Two-rank MPI ping-pong target used for live PMPI preload verification.
- `docker-compose.slurm.yml`, `Dockerfile.slurm`, `slurm.conf`, `slurm-entrypoint.sh`: Local two-container Slurm + OpenMPI test environment.
- `run_slurm_docker_tests.mjs`: Node.js runner exercising the Docker Slurm test harness.
- `test_build_deb.py`: Python checks for Debian package build scripts.
- `test_prepare_mkdocs_from_wiki.py`: Python checks for MkDocs wiki preparation scripts.

## Verification

Run Python script checks with `python3 -m unittest discover -s tests/scripts` (Docker Slurm tests are manual via `node tests/scripts/run_slurm_docker_tests.mjs`), and verify the repository build using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`
