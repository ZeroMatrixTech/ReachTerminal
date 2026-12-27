#!/usr/bin/env python3
"""Run all mutating integration tests in a fresh private cluster and state directory."""
import argparse,json,os,shutil,socket,subprocess,sys,tarfile,tempfile,time,urllib.request
from pathlib import Path
root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--native-package',type=Path,help='Test a locally built native archive in a fresh directory')
args=parser.parse_args()
def executable(name):
 p=root/'.local/deps/usr/lib/postgresql/18/bin'/name
 if p.exists():return str(p)
 import shutil
 q=shutil.which(name)
 if q:return q
 return str(Path(subprocess.check_output(['pg_config','--bindir'],text=True).strip())/name)
state=root/'.local/test-runs';state.mkdir(parents=True,exist_ok=True)
run=Path(tempfile.mkdtemp(prefix='isolated-',dir=state));run.chmod(0o700)
if sys.flags.optimize:raise SystemExit('Run tests with assertions enabled')
programs=root/'build'
if args.native_package:
 programs=run/'programs'
 programs.mkdir(mode=0o700)
 expected={'reachterminal','reachterminal-desktop','start.sh','LICENSE','README.txt','strategy_metadata.py','driver_references.py'}
 with tarfile.open(args.native_package,'r:gz') as archive:
  members=archive.getmembers()
  if len({Path(m.name).parts[0] for m in members})!=1:raise RuntimeError('Expected one package root')
  if (Path(members[0].name).parts[0]).endswith('-local-libs'):
   expected.update({'lib/libpq.so.5','lib/libcpp-httplib.so.0.26','licenses/libpq5.txt','licenses/libcpp-httplib0.26.txt'})
  if len(members)!=len(expected) or {str(Path(*Path(m.name).parts[1:])) for m in members}!=expected:
   raise RuntimeError('Unexpected native archive file list')
  for member in members:
   path=Path(member.name)
   if not member.isfile() or path.is_absolute() or not path.parts[0].startswith('ReachTerminal-'):
    raise RuntimeError('Unexpected native archive entry')
   target=programs.joinpath(*path.parts[1:])
   target.parent.mkdir(exist_ok=True)
   with archive.extractfile(member) as src,target.open('xb') as out:shutil.copyfileobj(src,out)
   if path.name.startswith('reachterminal') or path.name=='start.sh':
    if member.mode & 0o100 == 0:raise RuntimeError('Missing executable bit')
    target.chmod(0o700)
 subprocess.run(['bash','-n',programs/'start.sh'],check=True)
 print(f'Native archive: {len(expected)} expected files, startup syntax checked',flush=True)
env={k:v for k,v in os.environ.items() if not k.startswith(('PG','REACH_'))}
env.update(NO_PROXY='127.0.0.1,localhost',no_proxy='127.0.0.1,localhost')
env['LD_LIBRARY_PATH']=str(root/'.local/deps/usr/lib/x86_64-linux-gnu')+(':'+env['LD_LIBRARY_PATH'] if env.get('LD_LIBRARY_PATH') else '')
def command(args,**kw):return subprocess.run([str(x) for x in args],env=env,check=True,**kw)
def free_port():
 with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
pg_port=free_port();http_port=free_port();url=f'http://127.0.0.1:{http_port}'
with socket.socket() as s:s.bind(('127.0.0.1',5001)) # Refuse an existing mock or real process.
socket_dir=Path(tempfile.mkdtemp(prefix='reach-test-socket-'));socket_dir.chmod(0o700);(run/'app').mkdir()
# Test-only fixture directory. No user caches are copied or consulted.
import datetime as dt,math
refs=run/'app'/'synthetic-references'
refs.mkdir(mode=0o700)
for series in ('NASDAQNQGIT','DGS3MO','SP500'):
 tag='SYNTHETIC' if series!='SP500' else 'FRED'  # deliberately mismatched synthetic canary
 rows=[tag+',2026-12-03','observation_date,'+series]
 for n in range(58):
  day=dt.date(2026,10,7)+dt.timedelta(days=n)
  if day.weekday()>=5:continue
  value=3.65 if series=='DGS3MO' else round(100+n*.16+2*math.sin(n/4)+.8*math.cos(n/2),3)
  rows.append(f'{day},{value}')
 (refs/(series+'.csv')).write_text('\n'.join(rows)+'\n')
# Deterministic independent series, never obtained from a user data directory.
import driver_references as drivers
data_dir=run/'app'/'synthetic-drivers'
data_dir.mkdir(mode=0o700)
dates=[(dt.date(2026,10,7)+dt.timedelta(days=i)).isoformat() for i in range(58)]
prices={code:{day:100+2*math.cos(i*.38+j*.43)+.12*i for i,day in enumerate(dates)} for j,code in enumerate(drivers.CODES)}
factors={'developed':{day:[.008*math.sin((j+2)*.154*i+.2*j) for j in range(6)]+[.0001] for i,day in enumerate(dates)}}
for kind,series in [('prices',prices),('factors',factors)]:
 (data_dir/(kind+'.json')).write_text(json.dumps(dict(mode='test',type=kind,version=1,vintage='2026-12-03',series=series)))
import strategy_metadata as metadata
synthetic=run/'app'/'synthetic-strategy'
synthetic.mkdir(mode=0o700)
contract=b'<Trade reportDate="20261008" dateTime="20261008;100000" tradeID="9" assetCategory="STK" levelOfDetail="EXECUTION" conid="7777" issuerCountryCode="ZZ" currency="USD" symbol="SYNTH" isin="TEST-ISIN"/>'
xml=b'<FlexQueryResponse type="AF"><FlexStatement accountId="TEST_HISTORY" fromDate="20261008" toDate="20261008">'+contract+b'</FlexStatement></FlexQueryResponse>'
example=dict(isin='TEST-ISIN',currency='USD',sector='Information Technology',industry='Synthetic Industry')
meta=metadata.build([xml],[example],'2026-12-01','test')
metadata.replace(synthetic/(meta['scope']+'.metadata.json'),json.dumps(meta).encode())
for name in ['examples']:(run/'app'/name).symlink_to(root/name,target_is_directory=True)
command(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-keyout',run/'mock-key.pem','-out',run/'mock-cert.pem','-days','2','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost','-addext','basicConstraints=critical,CA:TRUE'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
command([executable('initdb'),'-D',run/'pgdata','-A','trust','--no-locale','--encoding=UTF8'],stdout=subprocess.DEVNULL)
processes=[];started=False;db_env=env.copy()
try:
 command([executable('pg_ctl'),'-D',run/'pgdata','-l',run/'postgres.log','-o',f"-k '{socket_dir}' -p {pg_port} -h ''",'start'],stdout=subprocess.DEVNULL);started=True
 name='reachterminal_test_isolated'
 command([executable('createdb'),'-h',socket_dir,'-p',pg_port,name])
 env.update(REACH_ENV='test',REACH_ROOT=str(run/'app'),REACH_PORT=str(http_port),REACH_DATABASE_URL=f"host='{socket_dir}' port={pg_port} dbname={name}")
 if (programs/'lib').is_dir():
  env['LD_LIBRARY_PATH']=str(programs/'lib')
  print('Testing package with bundled library path only',flush=True)
 for args,log in [([sys.executable,root/'tests/ibkr_mock.py','--fixture-dir',run],'mock.log'),([programs/'reachterminal','serve'],'app.log')]:
  output=open(run/log,'w');processes.append(subprocess.Popen([str(x) for x in args],env=env,stdout=output,stderr=subprocess.STDOUT))
 for _ in range(60):
  if any(p.poll() is not None for p in processes):raise RuntimeError('Isolated process failed; inspect test logs')
  try:
   data=json.load(urllib.request.urlopen(url+'/api/health',timeout=1))
   if data.get('environment')=='test':break
  except OSError:pass
  time.sleep(.1)
 else:raise RuntimeError('Isolated server did not start')
 check_user=subprocess.run([sys.executable,root/'scripts/check-ibkr.py','--verify','--port',str(http_port)],
                           env=env,capture_output=True,timeout=5)
 if check_user.returncode!=2 or b'health HTTP 403' not in check_user.stdout:
  raise RuntimeError('Live diagnostic did not reject the test service at the environment check')
 print('Live diagnostic refused the isolated service before session access',flush=True)
 command([sys.executable,root/'tests/ibkr_gateway_test.py','--url',url,'--fixture-dir',run])
 command([sys.executable,root/'tests/integration.py','--url',url,'--root',root,'--report',run/'integration-report.json'])
 command([sys.executable,root/'tests/release_integration.py','--url',url])
 native=programs/'reachterminal-desktop'
 if native.exists():
  (run/'mock-mode').write_text('desktop')
  env['REACH_DESKTOP_PORT']=str(http_port)
  command([native,'--check-backend','--self-test'],timeout=5)
  rejection=subprocess.run([native,'--check-backend'],env=env,capture_output=True,timeout=5)
  if rejection.returncode!=1:raise RuntimeError('Native user profile did not refuse test backend')
  env['G_DEBUG']='fatal-criticals'
  native_args=[native,'--self-test','--snapshot',run/'native-desktop.png']
  if env.get('DISPLAY') or env.get('WAYLAND_DISPLAY'):command(native_args,timeout=90)
  else:
   xvfb=shutil.which('xvfb-run')
   if xvfb:env['GDK_BACKEND']='x11';command([xvfb,'-a',*native_args],timeout=90)
   else:raise RuntimeError('Native desktop built but no graphical test display; install xvfb')
  saved=next(synthetic.glob('*.labels.json'))
  if saved.stat().st_mode & 0o077 or json.loads(saved.read_text())['labels']!={}:
   raise RuntimeError('Synthetic labels were not cleared or have unsafe file permissions')
  for view in ('statements','performance','investment','risk','strategy','matrix','rolling','labels','drivers','factors','brinson','stress','impact','influence','tail','budget','factor-trend','joint','greeks'):
   image=run/('native-desktop.png.'+view+'.png')
   if not image.is_file() or image.stat().st_size<1024:raise RuntimeError('Missing preview for '+view)
 print('ISOLATED_TEST_REPORTS='+str(run))
except BaseException:
 print('ISOLATED_TEST_LOGS='+str(run),file=sys.stderr,flush=True)
 for name in ('app.log','mock.log','postgres.log'):
  path=run/name
  if path.is_file():
   print('--- '+name+' (last 16384 bytes) ---',file=sys.stderr)
   with path.open('rb') as log:
    log.seek(max(0,path.stat().st_size-16384))
    print(log.read().decode('utf-8','replace'),file=sys.stderr,flush=True)
 raise
finally:
 for p in reversed(processes):
  p.terminate()
  try:p.wait(timeout=5)
  except subprocess.TimeoutExpired:p.kill();p.wait()
 if started:
  env=db_env
  command([executable('pg_ctl'),'-D',run/'pgdata','stop','-m','fast'],stdout=subprocess.DEVNULL)
 if not any(socket_dir.iterdir()):socket_dir.rmdir()
