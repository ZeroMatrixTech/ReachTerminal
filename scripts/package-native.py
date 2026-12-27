#!/usr/bin/env python3
"""Package native executables without device or user runtime state."""
import argparse, hashlib, platform, shutil, subprocess, tarfile
from pathlib import Path
from package_utils import install_programs
root=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser()
p.add_argument('--output', required=True)
p.add_argument('--local-libs',action='store_true',help='Include the two locally unpacked Ubuntu x86_64 client libraries and notices')
args=p.parse_args()
out=Path(args.output).resolve(); out.mkdir(parents=True, exist_ok=True)
name='ReachTerminal-0.1.0-native-linux-'+platform.machine()+('-local-libs' if args.local_libs else '')
folder=out/name
folder.mkdir(exist_ok=True)
files=['reachterminal-desktop','reachterminal','LICENSE','start.sh','README.txt','strategy_metadata.py','driver_references.py']
shutil.copyfile(root/'scripts/driver_references.py',folder/'driver_references.py')
shutil.copyfile(root/'scripts/strategy_metadata.py',folder/'strategy_metadata.py')
install_programs(root, folder, desktop=True)
if args.local_libs:
    if platform.machine()!='x86_64':raise SystemExit('Local dependency bundle requires x86_64')
    deps=root/'.local/deps/usr'
    needed=subprocess.check_output(['readelf','-d',folder/'reachterminal'],text=True)
    for lib,package in [('libpq.so.5','libpq5'),('libcpp-httplib.so.0.26','libcpp-httplib0.26')]:
        if '['+lib+']' not in needed:raise SystemExit('Unexpected backend library version for '+lib)
        name_in_package='lib/'+lib
        notice='licenses/'+package+'.txt'
        for source,dest in [(deps/'lib/x86_64-linux-gnu'/lib,name_in_package),
                            (deps/'share/doc'/package/'copyright',notice)]:
            if not source.resolve().is_relative_to(deps.resolve()):raise SystemExit('Invalid local package path')
            (folder/dest).parent.mkdir(exist_ok=True)
            shutil.copyfile(source,folder/dest)
            files.append(dest)
shutil.copy2(root/'LICENSE',folder/'LICENSE')
(folder/'start.sh').write_text('''#!/usr/bin/env bash
set -euo pipefail
base="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
: "${REACH_DATABASE_URL:?请设置本机用户 PostgreSQL 连接 REACH_DATABASE_URL}"
export REACH_ENV=user
export REACH_ROOT="${REACH_ROOT:-$base/workspace}"
export REACH_PORT="${REACH_PORT:-8788}"
export REACH_DESKTOP_PORT="$REACH_PORT"
[[ "$REACH_PORT" =~ ^[1-9][0-9]{0,4}$ && "$REACH_PORT" -le 65535 ]] || { echo "无效的本机端口" >&2; exit 1; }
if (exec 3<>/dev/tcp/127.0.0.1/"$REACH_PORT") 2>/dev/null; then
  echo "本机端口已占用，请选择空闲端口。" >&2
  exit 1
fi
umask 077
mkdir -p "$REACH_ROOT"
if [[ -d "$base/lib" ]]; then export LD_LIBRARY_PATH="$base/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"; fi
"$base/reachterminal" serve &
backend_pid=$!
cleanup() { kill "$backend_pid" 2>/dev/null || true; wait "$backend_pid" 2>/dev/null || true; }
trap cleanup EXIT INT TERM
unset REACH_DATABASE_URL REACH_ALPHA_API_KEY REACH_SEC_USER_AGENT PGPASSWORD
ready=false
for ((i=0;i<60;i++)); do
  if ! kill -0 "$backend_pid" 2>/dev/null; then break; fi
  if "$base/reachterminal-desktop" --check-backend >/dev/null 2>&1; then ready=true; break; fi
  sleep .5
done
if [[ "$ready" != true ]]; then echo "用户服务未就绪，请检查依赖、端口和 PostgreSQL 配置。" >&2; exit 1; fi
"$base/reachterminal-desktop"
''')
(folder/'start.sh').chmod(0o755)
(folder/'README.txt').write_text((root/'docs/native-desktop.md').read_text())
archive=out/(name+'.tar.gz')
with tarfile.open(archive,'w:gz') as target:
    for file in files: target.add(folder/file,arcname=name+'/'+file,recursive=False)
(out/(archive.name+'.sha256')).write_text(hashlib.sha256(archive.read_bytes()).hexdigest()+'  '+archive.name+'\n')
print(archive)
