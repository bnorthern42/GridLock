# Execution Targets (`src/core/execution/`)

Extensible, trust-gated, argv-only execution target providers powering the `Run On:` selector in `Run / Debug Configurations`.

## Contents

- `ExecutionTargetTypes.hpp`: Value structs for `ContainerTargetSettings`, `LxdLxcTargetSettings`, `RemoteTargetSettings`, `ExecutionTargetConfig`, `ExecutionCommandSpec`, `ExecutionDebugAttachSpec`, and `TargetAvailabilityResult`.
- `ExecutionTargetSecurity.hpp`, `ExecutionTargetSecurity.cpp`: Shared input validation and quote-aware argv tokenization rejecting leading `-` option injection, shell metacharacters, and plaintext credential keys.
- `IExecutionTargetProvider.hpp`: Pure-virtual execution target interface (`id`, `displayName`, `checkAvailability`, `beforeLaunchCommand`, `buildCommand`, `debugAttachSpec`, `createSettingsWidget`, `serialize`, `deserialize`).
- `ExecutionTargetRegistry.hpp`, `ExecutionTargetRegistry.cpp`: Process-wide registry pre-registering `local`, `container`, `lxd_lxc`, and `remote`, plus custom provider and UI widget factory registration.
- `LocalExecutionTarget.hpp`, `LocalExecutionTarget.cpp`: Default Local Host execution target (`execution_target = "local"`).
- `ContainerExecutionTarget.hpp`, `ContainerExecutionTarget.cpp`: Docker / Podman container target with runtime auto-detection, Dockerfile build step, bind mounts, ports, and `gdbserver`/`lldb-server` support.
- `LxdLxcExecutionTarget.hpp`, `LxdLxcExecutionTarget.cpp`: LXD (`lxc exec` / `lxc file push`) and LXC (`lxc-attach`) container target.
- `RemoteExecutionTarget.hpp`, `RemoteExecutionTarget.cpp`: Remote SSH / `gdbserver` / `lldb-server` target with SCP/rsync deploy and non-interactive `Test Connection`.
