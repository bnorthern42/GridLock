#!/usr/bin/env bash
set -euo pipefail

# Backward-compatible wrapper around scripts/install.sh for system-wide /usr/local installs.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${SCRIPT_DIR}/install.sh" --prefix /usr/local --yes "$@"
