#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export LD_LIBRARY_PATH="$repo_dir/.local/deps/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export REACH_PORT="${REACH_PORT:-8788}"
export REACH_DESKTOP_PORT="$REACH_PORT"
export REACH_ENV=user
desktop="$repo_dir/build/reachterminal-desktop"
if [[ ! -x "$desktop" || ! -x "$repo_dir/build/reachterminal" ]] ||
   [[ -n "$(find "$repo_dir"/{desktop,CMakeLists.txt} -type f -newer "$desktop" -print -quit)" ]] ||
   [[ -n "$(find "$repo_dir"/{backend,frontend,db,CMakeLists.txt,scripts/embed_assets.py} -type f -newer "$repo_dir/build/reachterminal" -print -quit)" ]]; then
  "$repo_dir/scripts/dev.sh" --build-only
fi
if [[ ! -x "$desktop" ]]; then
  echo "请安装 GTK 3 开发库并启用 REACH_BUILD_DESKTOP 后重新编译。" >&2
  exit 1
fi
health() { env -u REACH_DATABASE_URL -u REACH_ALPHA_API_KEY -u REACH_SEC_USER_AGENT -u PGPASSWORD "$desktop" --check-backend >/dev/null 2>&1; }
backend_pid=""
cleanup() { if [[ -n "$backend_pid" ]]; then kill "$backend_pid" 2>/dev/null || true; wait "$backend_pid" 2>/dev/null || true; fi; }
trap cleanup EXIT INT TERM
if health; then :; else
  # An occupied port must never cause a second workspace to be initialized.
  python3 - "$REACH_PORT" <<'PYPORT'
import re,socket,sys
port=sys.argv[1]
if not re.fullmatch(r"[1-9][0-9]{0,4}",port) or int(port)>65535:
    sys.exit("无效的本机端口")
with socket.socket() as sock:
    sock.settimeout(1)
    if sock.connect_ex(("127.0.0.1",int(port))) == 0:
        sys.exit("端口已占用，工作区或接口版本不匹配。请先核对环境并重启旧服务。")
PYPORT
  mkdir -p "$repo_dir/.local"
  (umask 077; exec "$repo_dir/scripts/live.sh") >"$repo_dir/.local/desktop-backend.log" 2>&1 &
  backend_pid=$!
  ready=false
  for ((i=0;i<120;i++)); do
    if health; then ready=true; break; fi
    if ! kill -0 "$backend_pid" 2>/dev/null; then break; fi
    sleep 1
  done
  if [[ "$ready" != true ]]; then echo "本地服务未就绪，请查看 .local/desktop-backend.log。" >&2; exit 1; fi
fi
unset REACH_DATABASE_URL REACH_ALPHA_API_KEY REACH_SEC_USER_AGENT PGPASSWORD
"$desktop"
