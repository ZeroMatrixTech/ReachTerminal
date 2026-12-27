#!/usr/bin/env python3
"""Build a private lookup from local Activity Flex reports. Never change the ledger or tags."""
import argparse
import csv
import datetime
import hashlib
import io
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from decimal import Decimal, ROUND_HALF_UP

MARKETS = ('NMS', 'NGM', 'NCM', 'NYQ', 'GER')
BASE = 'https://raw.githubusercontent.com/JerBouma/FinanceDatabase/main/database/equities/'
UNKNOWN = '未知'


def ensure(condition, message):
    if not condition:
        raise ValueError(message)


def private(folder):
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    s = folder.lstat()
    ensure(stat.S_ISDIR(s.st_mode) and s.st_uid == os.getuid() and not s.st_mode & 0o077,
           'Expected an owner-only directory')


def replace(path, data):
    ensure(not path.is_symlink() and (not path.exists() or path.is_file()), 'Invalid output')
    fd, tmp = tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        Path(tmp).unlink(missing_ok=True)


def rows(data):
    reader = csv.DictReader(io.StringIO(data.decode('utf-8-sig')))
    ensure({'symbol', 'name', 'currency', 'isin', 'cusip', 'sector', 'industry'} <= set(reader.fieldnames or []),
           'Unknown market reference schema')
    return reader


def refresh(folder):
    private(folder)
    for code in MARKETS:
        # Fixed full-exchange files only. No local identifiers in any request.
        data = subprocess.run(['curl', '-q', '-fsS', '--max-time', '60', '--max-filesize', '60000000',
                               BASE + code + '.csv'], capture_output=True, check=True, timeout=65).stdout
        ensure(next(rows(data), None), 'Empty market reference')
        replace(folder / (code + '.csv'), data)


def iso(s):
    ensure(re.fullmatch('[0-9]{8}', s), 'Expected a Flex calendar date')
    return datetime.date.fromisoformat(s[:4] + '-' + s[4:6] + '-' + s[6:]).isoformat()


def field(s):
    return bool(s and len(s) <= 128 and s == s.strip() and s.isprintable())


def classify(t, market):
    if t.get('subCategory') == 'ETF':
        return 'ETF · 未穿透', 'ETF · 未穿透', 'fund'
    first, second = set(), set()
    for r in market.get(t['currency'], ()):
        if not (field(r['industry']) and field(r['sector'])):
            continue
        pair = (r['sector'], r['industry'])
        if t.get('isin') and r['isin'] == t['isin']:
            first.add(pair)
        elif (t.get('subCategory') == 'ADR' and t.get('cusip') and r['cusip'] == t['cusip']
              and r['symbol'] == t['symbol'] and r['name'] and t.get('description')
              and r['name'].upper().split()[0] == t['description'].upper().split()[0]):
            second.add(pair)
    if len(first) == 1:
        return *first.pop(), 'isin'
    if not first and len(second) == 1:
        return *second.pop(), 'adr_cusip'
    return UNKNOWN, UNKNOWN, 'unknown'


def build(documents, references, vintage, mode):
    """Pure join. Synthetic callers pass all inputs in memory."""
    ensure(mode in ('user', 'test'), 'Invalid environment')
    market = {}
    for r in references:
        market.setdefault(r['currency'], []).append(r)
    account, contracts, cash, actions, seen = None, {}, {}, {}, set()
    closes = {}
    rates, currencies = {}, set()
    for raw in documents:
        ensure(len(raw) <= 128 * 1024**2 and b'\0' not in raw and b'<!' not in raw, 'Invalid Flex document')
        root = ET.fromstring(raw)
        ensure(root.tag == 'FlexQueryResponse' and root.get('type') == 'AF', 'Expected Activity Flex XML')
        for s in root.iter('FlexStatement'):
            owner = s.get('accountId', '')
            valid = (re.fullmatch('[A-Z]{1,3}[0-9]{4,16}', owner) and not owner.startswith('DU')
                     if mode == 'user' else re.fullmatch('A|TEST_[A-Za-z0-9_-]+', owner))
            ensure(valid and (account is None or owner == account), 'Unexpected account or workspace')
            account = owner
            day = iso(s.get('toDate', ''))
            ensure(day == iso(s.get('fromDate', '')) and day not in seen, 'Expected distinct daily statements')
            seen.add(day)
            for x in s.iter():
                ensure(not x.get('accountId') or x.get('accountId') == owner, 'Mixed Flex accounts')
                if x.tag == 'CashReportCurrency' and x.get('currency') not in ('USD', 'BASE_SUMMARY'):
                    currencies.add(x.get('currency'))
                if x.tag == 'ConversionRate':
                    c = x.get('fromCurrency', '')
                    ensure(re.fullmatch('[A-Z]{3}', c) and x.get('toCurrency') == 'USD' and
                           iso(x.get('reportDate', '')) == day, 'Invalid historical FX reference')
                    col = rates.setdefault(c, {})
                    ensure(day not in col, 'Duplicate historical FX rate')
                    val = Decimal(x.get('rate', ''))
                    # Some statements include negative placeholders for unrelated
                    # currency pairs. Only evaluate currencies actually held.
                    col[day] = val
                if x.tag not in ('Trade', 'CashTransaction'):
                    continue
                ensure(iso(x.get('reportDate', '')) == day, 'Event date mismatch')
                if x.tag == 'Trade' and x.get('assetCategory') != 'STK':
                    continue
                if x.tag == 'CashTransaction' and not x.get('conid'):
                    continue
                ensure(x.get('conid', '').isdigit(), 'Missing contract ID')
                key = 'ibkr:' + x.get('conid')
                if x.tag == 'Trade':
                    ensure(x.get('levelOfDetail') == 'EXECUTION' and x.get('tradeID', '').isdigit(),
                           'Expected stock executions')
                    row = x.attrib
                    # A fully sold holding has no OpenPosition mark. Preserve its
                    # independent execution-day close without changing the ledger.
                    if row.get('closePrice') and Decimal(row['closePrice']) > 0:
                        ensure(row['tradeID'] not in closes, 'Duplicate close')
                        closes[row['tradeID']] = dict(instrument=key, date=day, currency=row['currency'],
                            quantity=row['quantity'], price=row['tradePrice'], close=float(row['closePrice']))
                    if key in contracts:
                        for f in ('isin', 'symbol', 'currency', 'issuerCountryCode', 'subCategory'):
                            ensure(contracts[key].get(f) == row.get(f), 'Inconsistent contract metadata')
                    order = lambda t: (t['reportDate'], t['dateTime'], int(t['tradeID']))
                    if key not in contracts or order(row) < order(contracts[key]):
                        contracts[key] = row
                else:
                    tx = x.get('transactionID', '')
                    ensure(tx.isdigit() and tx not in cash, 'Invalid or duplicate posting ID')
                    amount = Decimal(x.get('amount')).quantize(Decimal('.000001'), rounding=ROUND_HALF_UP)
                    act = x.get('actionID')
                    cash[tx] = dict(instrument=key, date=day, currency=x.get('currency'), amount=str(amount),
                                    action=act, ex='', known=day)
                    if act and x.get('exDate') and x.get('type') in ('Dividends', 'Payment In Lieu Of Dividends'):
                        ex = iso(x.get('exDate'))
                        ensure(ex <= day and actions.get((key, act), (ex,))[0] == ex, 'Conflicting ex-date')
                        actions[key, act] = (ex, min(day, actions.get((key, act), (ex, day))[1]))
    ensure(account and seen, 'Missing daily Activity Flex exports')
    for row in cash.values():
        action = row.pop('action')
        if (row['instrument'], action) in actions:
            row['ex'], row['known'] = actions[row['instrument'], action]
    instruments = {}
    for key, t in contracts.items():
        sector, industry, method = classify(t, market)
        country = t.get('issuerCountryCode', '')
        instruments[key] = dict(symbol=t['symbol'], currency=t['currency'], first=iso(t['reportDate']),
                                trade=t['tradeID'], country=country if re.fullmatch('[A-Z]{2}', country) else UNKNOWN,
                                kind=t.get('subCategory', ''), sector=sector, industry=industry, match=method)
    used_rates = {}
    for c, series in rates.items():
        if c in currencies:
            ensure(all(v.is_finite() and v > 0 for v in series.values()), 'Invalid historical FX rate')
            used_rates[c] = {day: float(v) for day, v in series.items()}
    scope = hashlib.sha256(f'ReachTerminal.strategy.v1/{mode}/{account}'.encode()).hexdigest()
    return dict(mode=mode, type='metadata', version=1, scope=scope, vintage=vintage,
                instruments=instruments, cash=cash, closes=closes,
                historical_fx=used_rates)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--refresh', action='store_true', help='Fetch five public exchange files before using XML')
    args = parser.parse_args()
    ensure(os.getenv('REACH_ENV', 'user') == 'user', 'Only available in the user workspace')
    root = Path.home() / '.local/share/ReachTerminal'
    cache, folder, out = root/'classification', root/'flex', root/'strategy'
    if args.refresh:
        refresh(cache)
    refs, stamps = [], []
    for code in MARKETS:
        path = cache / (code + '.csv')
        ensure(not path.is_symlink(), 'Invalid classification cache')
        if path.is_file():
            refs.extend(rows(path.read_bytes()))
            stamps.append(datetime.date.fromtimestamp(path.stat().st_mtime).isoformat())
    ensure(not folder.is_symlink() and not cache.is_symlink(), 'Invalid input location')
    paths = sorted(folder.glob('ReachTerminal-History-*.xml'))
    ensure(all(not p.is_symlink() and p.is_file() for p in paths), 'Invalid Flex path')
    meta = build((p.read_bytes() for p in paths), refs, max(stamps, default=datetime.date.today().isoformat()), 'user')
    private(out)
    data = json.dumps(meta, allow_nan=False, ensure_ascii=False, separators=(',', ':')).encode()
    ensure(len(data) <= 8 * 1024**2, 'Metadata exceeds local limit')
    replace(out / (meta['scope'] + '.metadata.json'), data)
    methods = [x['match'] for x in meta['instruments'].values()]
    print('Contracts', len(methods), 'Cash links', len(meta['cash']), 'Reference files', len(stamps),
          {k: methods.count(k) for k in sorted(set(methods))})


if __name__ == '__main__':
    try:
        main()
    except ValueError as exc:
        raise SystemExit('Classification failed. Check account, dates and export fields.') from None
    except (OSError, KeyError, TypeError, ArithmeticError, ET.ParseError, subprocess.SubprocessError):
        raise SystemExit('Classification failed. Check local files and public reference availability.') from None
