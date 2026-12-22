# Security Policy

## Supported Versions

GridLock is pre-`1.0.0` software. Best-effort security fixes target the latest `0.18.x` release line on `master`.

| Version | Supported |
| :--- | :---: |
| `0.18.x` | Yes |
| `< 0.18.0` | No |

## Reporting a Vulnerability

Please do **not** open a public GitHub issue for security vulnerabilities.

Instead, report issues privately using GitHub Security Advisories: open the repository's **Security** tab and click **Report a vulnerability**.

When reporting, include:
- A brief description and steps to reproduce
- Your GridLock version
- Relevant environment details (Linux distro, Wayland/X11, GDB/LLDB version, and MPI implementation/version if applicable)

For technical details on plugin sandboxing and workspace trust, see `docs/Plugin-Architecture-and-Lifecycle.md`.
