#!/usr/bin/env python3
"""Refresh the public price indices and developed-market daily factors, without reading any account."""
import csv
import datetime as dt
import io
import json
import math
import os
from pathlib import Path
import subprocess
from concurrent.futures import ThreadPoolExecutor
import zipfile

from strategy_metadata import private, replace, ensure

SECTORS = ('10', '15', '20', '30', '35', '40', '45', '50', '55', '60', '65')
CODES = ['NASDAQNQGI'] + ['NASDAQNQG' + n for n in SECTORS]
FRED = 'https://fred.stlouisfed.org/graph/fredgraph.csv?id='
FRENCH = 'https://mba.tuck.dartmouth.edu/pages/faculty/ken.french/ftp/'
STYLE = ('Mkt-RF', 'SMB', 'HML', 'RMW', 'CMA', 'RF')
FILES = {'Developed_5_Factors_Daily_CSV.zip': STYLE, 'Developed_Mom_Factor_Daily_CSV.zip': ('WML',)}


def download(url):
    return subprocess.run(['curl', '-q', '-fsS', '--noproxy', '*', '--max-time', '45',
                           '--max-filesize', '4000000', '-A', 'libcurl/8.18.0 ReachTerminal/0.1.0',
                           url], check=True, capture_output=True, timeout=50).stdout


def index(data, code, today):
    reader = csv.reader(io.StringIO(data.decode('ascii')))
    ensure(next(reader) == ['observation_date', code], 'Index header mismatch')
    prev, points = '', {}
    for key, raw in reader:
        day = dt.date.fromisoformat(key)
        ensure(prev < key and key == day.isoformat() and day <= today, 'Invalid index chronology')
        prev = key
        if raw not in ('', '.'):
            v = float(raw)
            ensure(0 < v < 1e10, 'Invalid index level')
            points[key] = v
    return points


def factors(data, columns, today):
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        files = archive.infolist()
        ensure(len(files) == 1 and files[0].file_size < 4000000 and files[0].filename.lower().endswith('.csv'),
               'Expected a single factor CSV')
        text = archive.read(files[0]).decode('ascii')
    header = ['', *columns]
    rows = ([s.strip() for s in row] for row in csv.reader(io.StringIO(text)))
    ensure(any(row == header for row in rows), 'Unexpected factor header')
    points, prev = {}, ''
    for row in rows:
        if not row:
            continue
        ensure(len(row) == len(header) and len(row[0]) == 8 and row[0].isdigit(), 'Invalid daily factor row')
        key = row[0]
        day = dt.date.fromisoformat(key[:4] + '-' + key[4:6] + '-' + key[6:])
        ensure(prev < key and day <= today, 'Invalid factor dates')
        prev = key
        values = [float(x) for x in row[1:]]
        if -99.99 in values or -999 in values:
            continue
        ensure(all(math.isfinite(x) and abs(x) < 100 for x in values), 'Invalid factor scale')
        points[day.isoformat()] = [x / 100 for x in values]
    return points


def combine(style, momentum):
    return {d: style[d][:5] + momentum[d] + style[d][5:] for d in style if d in momentum}


def publish(path, kind, series, today):
    doc = dict(version=1, mode='user', type=kind, vintage=today.isoformat(), series=series)
    ensure(not path.is_symlink(), 'Invalid cache path')
    old = json.loads(path.read_bytes()) if path.exists() else {}
    if old:
        ensure(old['mode'] == 'user' and old['type'] == kind and old['version'] == 1 and
               old['series'].keys() == series.keys(), 'Unexpected prior cache')
    for key, points in series.items():
        ensure(len(points) >= 500, 'Truncated public series')
        if old:
            ensure(old['series'][key].keys() <= points.keys(), 'Refresh would lose observations')
    data = json.dumps(doc, allow_nan=False, separators=(',', ':')).encode()
    ensure(len(data) <= 8 * 1024**2, 'Public cache too large')
    replace(path, data)
    print(kind, len(series), 'series, latest common coverage through', min(max(x) for x in series.values()))


def main():
    ensure(os.getenv('REACH_ENV', 'user') == 'user', 'Public refresh disabled outside user environment')
    folder = Path.home() / '.local/share/ReachTerminal/drivers'
    private(folder)
    today = dt.date.today()
    failed = []
    for kind in ('prices', 'factors'):
        try:
            if kind == 'prices':
                with ThreadPoolExecutor(3) as pool:
                    data = pool.map(download, [FRED + k for k in CODES])
                    series = {k: index(raw, k, today) for k, raw in zip(CODES, data)}
            else:
                style, momentum = [factors(download(FRENCH + f), columns, today) for f, columns in FILES.items()]
                series = {'developed': combine(style, momentum)}
            publish(folder / (kind + '.json'), kind, series, today)
        except (ValueError, KeyError, TypeError, IndexError, OSError, StopIteration, csv.Error,
                zipfile.BadZipFile, subprocess.SubprocessError) as err:
            print(kind, 'update failed, previous cache retained', type(err).__name__)
            failed.append(kind)
    if failed:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
