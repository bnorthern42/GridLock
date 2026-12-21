# GridLock Engineering Roadmap

GridLock tracks active milestone plans in `docs/` alongside the shipped release history:

* **Next Milestone `v0.18.5` (E2E Test Harness Update Only):** No major new IDE features are planned for `v0.18.5`. Scope is strictly limited to implementing the multi-target pre-tag E2E test harness under `tests/e2e/` (Phases 1 to 4) plus routine bug fixes and polish. Major feature work is deferred to `v0.19.0+`. See [`docs/Roadmap-v0.18.md`](docs/Roadmap-v0.18.md).
* **Released `v0.18.0` Roadmap (Done / Released):** [`docs/Roadmap-v0.18.md`](docs/Roadmap-v0.18.md)
* **Shipped `v0.17` Roadmap:** [`docs/Roadmap.md`](docs/Roadmap.md)
* **Stability & Modernization Audit:** [`docs/Stability-Audit.md`](docs/Stability-Audit.md)
* **Shipped Release History:** [`CHANGELOG.md`](CHANGELOG.md)

## `v0.18.5` Scope (Maintenance & E2E Test Harness Update)

No major new IDE features are planned for `v0.18.5`. Major feature work is deferred to `v0.19.0+`.

- **Phase 1 (Local Desktop Xvfb Runner):** Build `tests/e2e/run_pre_tag.sh` with a strict YAML schema, candidate SHA-256 build manifest, three deterministic smoke scenarios with whole-file byte comparisons, and negative-control self-tests.
- **Phase 2 (Multi-Target Packaging Adapters):** Add SSH, native ARM board, Docker (native vs emulated mode tracking), and QEMU clean-install packaging adapters.
- **Phase 3 (Debugger & HPC End-to-End Workflows):** Add GDB/MI and LLDB-DAP debugger backend, Slurm, MPI multi-rank, and OpenMP end-to-end workflows with bounded cleanup verification.
- **Phase 4 (Catalog & Release Gate Report):** Add an expanded UI surface catalog and frozen release-gate Markdown report.
- **Routine Maintenance:** Targeted bug fixes and polish as needed while keeping feature work out of `v0.18.5`.
