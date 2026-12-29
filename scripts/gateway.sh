#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[[ "${REACH_ENV:-user}" == "user" ]] || { echo "Real Gateway cannot start from a test/demo runtime." >&2; exit 1; }
gateway_dir="${REACH_GATEWAY_DIR:-$repo_dir/.local/clientportal}"
# A machine-local selection file contains only a Java home directory, never shell code.
if [[ -z "${REACH_JAVA_HOME:-}" && -f "$repo_dir/.local/gateway-java-home" ]]; then
  IFS= read -r REACH_JAVA_HOME < "$repo_dir/.local/gateway-java-home" || [[ -n "${REACH_JAVA_HOME:-}" ]]
  [[ "$REACH_JAVA_HOME" == /* ]] || { echo "Expected an absolute local Java home" >&2; exit 1; }
fi
if [[ -n "${REACH_JAVA_HOME:-}" ]]; then
 java_executable="$REACH_JAVA_HOME/bin/java"
else
 java_executable="$(command -v java || true)"
fi
JAVA_HOME="$(python3 "$repo_dir/scripts/runtime_guard.py" --java "$java_executable" --java-home)"
export JAVA_HOME
export PATH="$JAVA_HOME/bin:$PATH"
[[ -f "$gateway_dir/root/conf.yaml" ]] || { echo 'Download and extract the official Client Portal Gateway; see docs/ibkr.md.' >&2; exit 1; }
python3 "$repo_dir/scripts/device_guard.py" "$gateway_dir"
if [[ "${1:-}" == "--check" ]]; then
  [[ -f "$gateway_dir/bin/run.sh" ]] || { echo 'Missing Gateway launcher' >&2; exit 1; }
  echo "Gateway prerequisites passed. Java home: $JAVA_HOME"
  exit 0
fi
[[ $# == 0 ]] || { echo 'Usage: gateway.sh [--check]' >&2; exit 1; }
cd "$gateway_dir"
exec bash bin/run.sh root/conf.yaml
