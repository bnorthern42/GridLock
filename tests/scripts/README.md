# Test Harnesses & Packaging Checks (`tests/scripts/`)

Standalone helper scripts, sample MPI/pthread test targets, Python script unit tests, and Docker-based Slurm integration fixtures.

## Contents

- `mpi_pingpong.cpp`: Minimal 2-rank cross-host MPI ping-pong probe for live PMPI preload and local Slurm Docker verification.
- `pthread_contention_smoke.c`: Synthetic pthread helper binary (`gl_holder` / `gl_waiter`) for `LD_PRELOAD` mutex contention and condition-variable smoke testing.
- `docker-compose.slurm.yml`, `Dockerfile.slurm`, `slurm.conf`, `slurm-entrypoint.sh`: Local two-container Slurm + OpenMPI test environment.
- `run_slurm_docker_tests.mjs`: Node.js runner exercising the Docker Slurm test harness.
- `test_build_deb.py`: Python unit checks for Debian package build scripts.
- `test_prepare_mkdocs_from_wiki.py`: Python unit checks for MkDocs wiki preparation scripts.

## Verification

Run Python script checks with `python3 -m unittest discover -s tests/scripts` (Docker Slurm tests are manual via `node tests/scripts/run_slurm_docker_tests.mjs`), and verify the repository test suite using any supported build system:

- **Bazel:** `bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`
