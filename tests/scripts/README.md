# Test Harnesses & Packaging Checks (`tests/scripts/`)

Standalone helper scripts, sample MPI test targets, and Docker-based Slurm integration fixtures.

## Contents

- `mpi_pingpong.cpp`: Two-rank MPI ping-pong target used for live PMPI preload verification.
- `docker-compose.slurm.yml`, `Dockerfile.slurm`, `slurm.conf`, `slurm-entrypoint.sh`: Local two-container Slurm + OpenMPI test environment.
- `run_slurm_docker_tests.mjs`: Node.js runner exercising the Docker Slurm test harness.
- `test_build_deb.py`: Python checks for Debian package build scripts.
- `test_prepare_mkdocs_from_wiki.py`: Python checks for MkDocs wiki preparation scripts.
