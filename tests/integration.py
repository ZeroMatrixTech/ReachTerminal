#!/usr/bin/env python3
"""Run only against a fresh disposable ReachTerminal database. No remote services."""
import argparse
import math
import datetime as dt
from decimal import Decimal as D, ROUND_HALF_UP
import json
from pathlib import Path
import random
import urllib.request
import urllib.error
from isolated_http import open_local, test_session

parser = argparse.ArgumentParser()
parser.add_argument('--url', default='http://127.0.0.1:8787')
parser.add_argument('--root', default=str(Path(__file__).resolve().parents[1]))
parser.add_argument('--report')
args = parser.parse_args()
root = Path(args.root)
checks = []
token = ''

def request(path, data=None, headers=None, expected=200, raw=False, authenticated=True):
    h = {'Content-Type': 'application/json'}
    if authenticated:
        h['X-Reach-Token'] = token
    h.update(headers or {})
    body = data if raw else json.dumps(data).encode() if data is not None else None
    req = urllib.request.Request(args.url+path, data=body, headers=h)
    try:
        res = open_local(req, timeout=60)
    except urllib.error.HTTPError as e:
        res = e
    text = res.read().decode()
    assert res.status == expected, (path, expected, res.status, text[:300])
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        return text

def check(ok, label):
    assert ok, label
    checks.append(label)

def near(a, b, label):
    check(abs(D(str(a))-D(str(b))) < D('0.00001'), label)

session = test_session(args.url)
token = session['token']
check(request('/api/health')['trading_enabled'] is False, 'no trading enabled')
counts = request('/api/data')['counts']
check(not any(counts.values()), 'fresh disposable database precondition')
request('/api/import', {}, authenticated=False, expected=403)
checks.append('write token required')
request('/api/export',headers={'X-Reach-Environment':'user'},expected=403)
request('/api/import',{},headers={'X-Reach-Environment':'user'},expected=403)
checks.append('desktop rejects changed workspace on reads and writes')
request('/api/import', {}, headers={'Origin': 'https://evil.example'}, expected=403)
checks.append('cross-origin write blocked')
request('/api/health', headers={'Host': 'evil.example'}, expected=403)
checks.append('DNS rebinding host blocked')
request('/api/orders', {}, expected=404)
checks.append('no broker order route')
demo = json.loads((root/'examples/demo.json').read_text())
result = request('/api/demo', {})
check(result['inserted'] == sum(map(len,demo.values())), 'demo complete atomic import')
request('/api/demo', {}, expected=400)
checks.append('demo cannot mix into nonempty database')
repeat = request('/api/import', demo)
check(repeat['inserted'] == 0 and repeat['duplicates'] == result['inserted'], 'whole dataset idempotent')
p = request('/api/portfolio?as_of=2026-10-09')
check(p['complete'] and len(p['positions']) == 3, 'global multicurrency valuation')
near(p['net_external_flows'], 132240, 'dated external flows independent oracle')
near(p['cash_value'], D('90878')+D('12797')*D('1.18')+D('39980')*D('.129'), 'multicurrency cash oracle')
near(p['nav']-p['net_external_flows'], p['economic_pnl'], 'account NAV-flow identity')
check(all(abs(r.get('cash_difference',r.get('quantity_difference',0)))<1e-6 for r in p['reconciliation']), 'all demo broker snapshots reconcile')
check(p['max_drawdown'] < 0, 'loss days retained in index')
check(p['performance']['ranges'][0]['label']=='ALL' and p['performance']['years'],
      'performance ranges and calendar years available')
near(p['performance']['ranges'][0]['cumulative'],p['curve'][-1]['return_index']/100-1,'range links agree with base 100 index')
near(p['curve'][-1]['nav'],p['nav'],'current and historical valuations agree')
stats = request('/api/data')['counts']
bad = dict(demo['trades'][0], price='999')
request('/api/import', {'trades':[bad], 'notes':[{'id':'must-not-persist','instrument':'demo:atlas','title':'invalid batch','body':'should rollback','date':'2026-10-09'}]}, expected=400)
check(request('/api/data')['counts']==stats, 'immutable collision leaves every table unchanged')
oversell = dict(demo['trades'][0], id='oversell',quantity='-999999',date='2026-10-10')
request('/api/import', {'trades':[oversell]}, expected=400)
check(request('/api/data')['counts']==stats, 'oversell transaction rollback')
request('/api/import', {'quotes':[dict(demo['quotes'][0],id='conflict-quote',price='1')]},expected=400)
checks.append('conflicting daily quotes blocked')
request('/api/import', {'fx':[dict(demo['fx'][0],id='conflict-fx',rate='9')]},expected=400)
checks.append('conflicting FX blocked')
check(len(request('/api/news?as_of=2026-10-09'))==3,'news source lifetime safe')
r = request('/api/research?instrument=demo%3Aatlas&as_of=2026-10-09')
check(r['metrics']['pe'] is not None and len(r['selected'])==10,'annual fundamentals and ratios')
annual=r['statements']['annual']
check(set(annual['sheets'])=={'income','balance','cashflow'} and len(annual['periods'])==2,
      'three aligned annual statements')
check(annual['sheets']['income'][0]['cells'][0]['accession'] and
      annual['sheets']['cashflow'][0]['cells'][0]['source_url'],'statement source links')
check(not r['statements']['quarter']['periods'],'annual disclosures never shown as quarters')
check(all(f['filed']<='2026-10-09' for f in r['history']),'research as-of disclosure filter')
check(not request('/api/research?instrument=demo%3Aatlas&as_of=2025-01-01')['selected'],'no future facts')
check(len(request('/api/peers?as_of=2026-10-09'))==3,'peer metrics available')
stress = request('/api/stress',{'as_of':'2026-10-09','equity_shock':-.1,'fx_shock':-.05})
expected = sum(D(str(x['market_value_base']))*(D('.9')*(D('1') if x['currency']=='USD' else D('.95'))-1) for x in p['positions'])
expected += sum(D(str(x['base_value']))*D('-.05') for x in p['cash'] if x['currency']!='USD')
near(stress['pnl'],expected,'joint equity/FX stress independent oracle')
request('/api/portfolio?as_of=2026-02-30',expected=400)
checks.append('invalid analysis date rejected')
a={'fcff':100,'growth':0,'wacc':.1,'terminal_growth':0,'net_debt':0,'shares':10,'years':5,'currency':'USD','sector':'Industrials'}
near(request('/api/dcf',a)['per_share'],100,'DCF perpetuity closed form')
grid=request('/api/dcf/sensitivity',a)
near(grid['rows'][1]['per_share'][1],grid['base']['per_share'],'DCF grid centre uses same assumptions')
near(grid['rows'][2]['per_share'][1],D(10)/D('0.11'),'DCF shifted discount rate')
edge=request('/api/dcf/sensitivity',dict(a,wacc=1))
check(edge['rows'][2]['per_share']==[None]*3 and edge['base']['per_share']==10,
      'invalid neighbours never hide base valuation')
request('/api/valuations',{'instrument':'demo:atlas','title':'wrong currency','date':'2026-10-09','assumptions':dict(a,currency='EUR')},expected=400)
checks.append('stored valuation bound to listing currency')
request('/api/dcf',dict(a,terminal_growth=.1),expected=400)
checks.append('DCF terminal condition blocked')
request('/api/valuations',{'instrument':'demo:atlas','title':'integration version','date':'2026-10-09','assumptions':a})
request('/api/notes',{'instrument':'demo:atlas','title':'integration note','date':'2026-10-09','body':'<script>must remain plain text</script>'})
r=request('/api/research?instrument=demo%3Aatlas&as_of=2026-10-09')
near(r['valuations'][-1]['result']['per_share'],100,'persisted valuation result')
check(len(r['notes'])==2,'research notes persisted')
fact=dict(next(f for f in demo['facts'] if f['instrument']=='demo:atlas' and f['concept']=='eps_diluted'),
          id='wrong-eps-units',value='9000',unit='shares')
request('/api/import',{'facts':[fact]})
near(request('/api/research?instrument=demo%3Aatlas&as_of=2026-10-09')['metrics']['pe'],
     r['metrics']['pe'],'share-count unit must not overwrite EPS')
split=dict(id='test-split',instrument='demo:atlas',account='DEMO',date='2026-10-10',ratio='2',
           source='Synthetic test',source_url='manual:test')
request('/api/import',{'splits':[split]})
after_split=request('/api/research?instrument=demo%3Aatlas&as_of=2026-10-10')
check(after_split['quote'] is None and after_split['metrics']['market_cap'] is None,
      'research rejects pre-split prices')
request('/api/import',{'quotes':[dict(demo['quotes'][0],id='new-price',instrument='demo:atlas',
          date='2026-10-10',price='50',currency='USD')]})
after_split=request('/api/research?instrument=demo%3Aatlas&as_of=2026-10-10')
check(after_split['metrics']['price']==50 and after_split['metrics']['pe'] is None
      and after_split['metrics']['market_cap'] is None,'unadjusted per-share facts suppressed after split')

# Independent Decimal FIFO oracle, deterministic sequence of mixed buys/sells and fees.
rng=random.Random(73021)
batch={'instruments':[{'id':'test:oracle','symbol':'ORACLE','name':'Synthetic FIFO oracle','exchange':'TEST','country':'US','currency':'USD','sector':'Industrials','asset_class':'STK'}], 'trades':[], 'quotes':[], 'cashflows':[]}
lots=[]; realized=D(0); cash=D(100000);qty=0
quant=D('.000001')
for n in range(35):
    buying=qty==0 or rng.random()<.6
    q=rng.randint(1,10) if buying else -rng.randint(1,min(qty,10))
    price=D(rng.randint(500,2500))/100;fee=D(rng.randint(0,100))/100
    date=(dt.date(2024,1,1)+dt.timedelta(days=n)).isoformat()
    gross=D(q)*price;cash-=gross+fee
    if q>0:lots.append([q,gross+fee])
    else:
        sell=-q; basis=D(0)
        while sell:
            take=min(sell,lots[0][0]);cost=lots[0][1] if take==lots[0][0] else (lots[0][1]*take/lots[0][0]).quantize(quant,rounding=ROUND_HALF_UP)
            basis+=cost;lots[0][0]-=take;lots[0][1]-=cost;sell-=take
            if lots[0][0]==0:lots.pop(0)
        realized+=-gross-fee-basis
    qty+=q
    batch['quotes'].append({'id':f'oracle-eod-{n:03}','instrument':'test:oracle','date':date,
                            'price':str(price),'currency':'USD','status':'demo',
                            'source':'Synthetic demo','source_url':'demo:oracle'})
    batch['trades'].append({'id':f'oracle-{n:03}','account':'TEST','instrument':'test:oracle','strategy':'oracle','date':date,'quantity':str(q),'price':str(price),'fee':str(fee),'currency':'USD','source':'Synthetic demo','source_url':'demo:oracle'})
batch['cashflows'].append({'id':'oracle-deposit','account':'TEST','strategy':'oracle','date':'2024-01-01','amount':'100000','currency':'USD','kind':'deposit','source':'Synthetic demo','source_url':'demo:oracle'})
batch['quotes'].append({'id':'oracle-mark','instrument':'test:oracle','date':'2024-03-01','price':'18','currency':'USD','status':'demo','source':'Synthetic demo','source_url':'demo:oracle'})
request('/api/import',batch)
op=request('/api/portfolio?as_of=2024-03-01')
row=next(x for x in op['positions'] if x['instrument']=='test:oracle')
near(row['quantity'],qty,'random oracle quantity')
near(row['cost_local'],sum(x[1] for x in lots),'random oracle remaining basis')
near(row['realized_local'],realized,'random oracle realized fees/FIFO')
near(op['cash_value'],cash,'random oracle cash')
near(row['unrealized_base'],D(qty)*18-sum(x[1] for x in lots),'random oracle unrealized')
sec_instrument=dict(batch['instruments'][0],id='test:sec',symbol='SEC',sec_cik='123')
request('/api/import',{'instruments':[sec_instrument]})
sec_raw=(root/'examples/sec-synthetic.json').read_bytes()
request('/api/import/sec?instrument=test%3Asec',sec_raw,raw=True)
before=request('/api/research?instrument=test%3Asec&as_of=2023-03-01')
after=request('/api/research?instrument=test%3Asec&as_of=2023-07-01')
near(before['selected'][0]['value'],100,'SEC API original as-of version')
near(after['selected'][0]['value'],95,'SEC API restatement as-of version')
near(before['annual_series'][0]['values'][0]['value'],100,'annual trend uses disclosed version')
near(after['annual_series'][0]['values'][0]['value'],95,'annual trend updates on amendment')
check(len(after['annual_series'][0]['values'])==1 and len(after['history'])==2,
      'annual comparison keeps all original filings in history')
repeat_sec=request('/api/import/sec?instrument=test%3Asec',sec_raw,raw=True)
check(repeat_sec['inserted']==0,'SEC raw-source idempotency')
sec_archived=json.loads(sec_raw)
gaap=sec_archived['facts']['us-gaap']
gaap['IncomeTaxExpenseBenefit']={'units':{'USD':[dict(gaap['Revenues']['units']['USD'][0],val=14)]}}
archived=dict(next(x for x in request('/api/export')['raw_sources'] if x['source']=='SEC CompanyFacts'),
              id='sec-raw-archive-test',document=sec_archived)
request('/api/import',{'raw_sources':[archived]})
counts=request('/api/data')['counts']
plan=request('/api/sec/reindex',{'instrument':'test:sec'})
check(plan=={'documents':2,'available':1,'inserted':0,'applied':False} and request('/api/data')['counts']==counts,
      'SEC archive preview checks old documents without writing')
request('/api/sec/reindex',{'instrument':'test:oracle','apply':True},expected=400)
request('/api/sec/reindex',{'instrument':'test:sec','apply':True},authenticated=False,expected=403)
check(request('/api/sec/reindex',{'instrument':'test:sec','apply':True})['inserted']==1,
      'SEC archive reindex adds missing facts for the registered CIK')
check(request('/api/sec/reindex',{'instrument':'test:sec','apply':True})['available']==0 and
      request('/api/data')['counts']==dict(counts,facts=counts['facts']+1),
      'SEC archive reindex preserves earlier facts and raw data, repeat is a no-op')
sec_extended=json.loads(sec_raw)
gaap=sec_extended['facts']['us-gaap']
q2=dict(start='2023-04-01',end='2023-06-30',filed='2023-08-03',accn='0000000123-23-000003',form='10-Q')
gaap['GrossProfit']={'units':{'USD':[dict(q2,val=40)],'EUR':[dict(q2,val=333)]}}
gaap['AssetsCurrent']={'units':{'USD':[dict({k:v for k,v in q2.items() if k!='start'},val=78)]}}
gaap['NetCashProvidedByUsedInInvestingActivities']={'units':{'USD':[
    dict(q2,start='2023-01-01',val=-90),dict(q2,val=-23)]}}
request('/api/import/sec?instrument=test%3Asec',json.dumps(sec_extended).encode(),raw=True)
def sec_statements(day):
    return request('/api/research?instrument=test%3Asec&as_of='+day)['statements']
check(not sec_statements('2023-08-02')['quarter']['periods'],'new SEC rows respect filing dates')
q=sec_statements('2023-08-03')['quarter']
check(q['periods']==[{'start':q2['start'],'end':q2['end']}],'quarterly period excludes six-month data')
for sheet,concept,value in [('income','gross_profit',40),('balance','current_assets',78),
                            ('cashflow','investing_cashflow',-23)]:
    row=next(row for row in q['sheets'][sheet] if row['concept']==concept)
    cell=row['cells'][0]
    near(cell['value'],value,'SEC quarterly '+concept+' aligned to USD')
    check(cell['form']=='10-Q' and cell['accession']==q2['accn'] and cell['tag'] in gaap,
          'SEC source provenance for '+concept)
request('/api/import/sec?instrument=demo%3Aatlas',sec_raw,raw=True,expected=400)
checks.append('wrong SEC entity binding rejected')
flex_raw=(root/'examples/flex-sample.xml').read_bytes()
request('/api/import/flex',flex_raw,raw=True)
repeat_flex=request('/api/import/flex',flex_raw,raw=True)
check(repeat_flex['inserted']==0,'Flex XML API idempotency')
def dashboard():
    return request('/api/portfolio?as_of=2026-10-09')['performance']
gap=dashboard()['ranges'][0]
check(gap['break_date']=='2024-01-01' and gap['cumulative'] is None,
      'missing initial Flex quote interrupts the return chain')
marks=[dict(batch['quotes'][-1],id='sample-flex-mark',instrument='ibkr:123',
            date='2024-01-01',price='100')]
for year in (2024,2025,2026):
    marks.append(dict(marks[0],id=f'flex-year-{year}',date=f'{year}-10-09',price=str(100+year-2023)))
request('/api/import',{'quotes':marks})
full=dashboard()
check(full['ranges'][0]['annualized'] is not None and
      full['ranges'][0]['break_date'] is None and full['ranges'][0]['stale_days']>0,
      'marked Flex holding restores long-run returns and discloses old quotes')
check(any(r['label']=='1Y' for r in full['ranges']) and len(full['years'])==3,
      'rolling and calendar intervals available in native test data')
request('/api/import/flex',b'<!DOCTYPE x [<!ENTITY t SYSTEM "file:///etc/passwd">]><x/>',raw=True,expected=400)
checks.append('XML external entity request blocked')
export=request('/api/export')
check(len(export['trades'])==len(demo['trades'])+36,'export roundtrip record count')
# Exercise native paging and missing cells with older synthetic disclosures.
earlier=[]
for year in range(2019,2024):
    for row in demo['facts']:
        if row['instrument']!='demo:atlas' or row['period_end']!='2024-12-31':
            continue
        prior=dict(row,id=f'early-{year}-'+row['id'],accession=f'DEMO-ATLS-{year}',
                   period_end=f'{year}-12-31',filed=f'{year+1}-03-01',
                   value=format(D(row['value'])*D(70+5*(year-2019))/100,'.6f'))
        if prior['period_kind']=='annual':prior['period_start']=f'{year}-01-01'
        earlier.append(prior)
request('/api/import',{'facts':earlier})
check(len(request('/api/research?instrument=demo%3Aatlas&as_of=2026-10-09')['statements']['annual']['periods'])==7,
      'annual views include older reporting pages')
# Ten years of synthetic cash observations exercise storage, transport and the GTK charts.
start=dt.date(2016,10,9)
end=dt.date(2023,12,31)
seed=dict(batch['cashflows'][0],id='decade-principal',date=start.isoformat(),amount='10000')
income=[dict(seed,id=f'decade-{day}',date=(start+dt.timedelta(days=day)).isoformat(),kind='interest',amount='1')
        for day in range(1,(end-start).days+1)]
request('/api/import',{'cashflows':[seed,*income]})
snapshot=request('/api/portfolio?as_of=2023-12-31')
check(len(snapshot['curve'])==len(income)+1>2000 and snapshot['nav']==10000+len(income),
      'database returns all daily valuations beyond 2000 observations')
near(snapshot['performance']['ranges'][0]['cumulative'],D(len(income))/10000,
     'daily cash return agrees with independent principal and income')
long_view=dashboard()
decade=next(r for r in long_view['ranges'] if r['label']=='10Y')
check(decade['start']==start.isoformat() and decade['end']=='2026-10-09' and
      decade['annualized'] is not None and decade['observations']>3000,
      'native workspace receives a complete ten-year range')
near(decade['cumulative'],long_view['ranges'][0]['cumulative'],'10Y agrees with identical whole-history dates')
# Synthetic account only. The reported cost after selling the second lot differs
# from the FIFO remainder. The FX commission settles in CAD, not USD.
def history_xml(second=False):
    day="20261009" if second else "20261008"
    def execution(n,q,price,gross,fee,basis,realized='0',asset='STK',notes=''):
        is_fx=asset=='CASH'
        sym,ccy=('USD.CAD','CAD') if is_fx else ('SYNTH','USD')
        net='0' if is_fx else str(D(gross)+D(fee))
        return f'''<Trade dateTime="{day};100000" tradeDate="{day}" reportDate="{day}" tradeID="{n}"
           assetCategory="{asset}" conid="7777" symbol="{sym}" description="Synthetic"
           currency="{ccy}" levelOfDetail="EXECUTION" transactionType="ExchTrade" multiplier="1"
           taxes="0" quantity="{q}" buySell="{'BUY' if D(q)>0 else 'SELL'}" tradePrice="{price}"
           proceeds="{gross}" netCash="{net}" ibCommission="{fee}" ibCommissionCurrency="USD"
           cost="{basis}" notes="{notes}" fifoPnlRealized="{realized}"/>'''
    def balance(c,start,end,fees):
        return f'''<CashReportCurrency currency="{c}" levelOfDetail="Currency" fromDate="{day}"
        toDate="{day}" startingCash="{start}" endingCash="{end}" commissions="{fees}"/>'''
    if second:
        trades=execution(12,-1,35,35,-1,-31,3,notes="IA;SL")
        cash=balance("CAD",49,49,0)+balance("USD",48,82, -1)
        tx=''
        start,stock,liquid,accrual,end,qty,basis,price=158,35,131,1,167,1,21,35
    else:
        trades=(execution(10,1,30,-30,-1,31)+execution(9,1,20,-20,-1,21)
                +execution(11,100,1,-100,-1,0,asset='CASH'))
        cash=balance("USD",0,48,-2)+balance("CAD",0,49,-1)
        tx='''<CashTransaction currency="CAD" transactionID="100" type="Deposits/Withdrawals"
               dateTime="20261007;110000" reportDate="20261008" amount="150"/>'''
        start,stock,liquid,accrual,end,qty,basis,price=0,61,97,0,158,2,52,'30.5'
    flow=0 if second else 150
    twr=(D(end)/(start+flow)-1)*100
    return f'''<FlexQueryResponse type="AF"><FlexStatements>
    <FlexStatement accountId="TEST_HISTORY" fromDate="{day}" toDate="{day}">
    <ChangeInNAV accountId="TEST_HISTORY" fromDate="{day}" toDate="{day}" currency="USD"
        depositsWithdrawals="{flow}" startingValue="{start}" endingValue="{end}" twr="{twr}"/>
    <EquitySummaryInBase><EquitySummaryByReportDateInBase reportDate="{day}" currency="USD"
        cash="{liquid}" stock="{stock}" total="{end}" dividendAccruals="{accrual}"/></EquitySummaryInBase>
    <OpenPositions><OpenPosition reportDate="{day}" conid="7777" assetCategory="STK" levelOfDetail="SUMMARY"
        symbol="SYNTH" currency="USD" position="{qty}" positionValue="{stock}" costBasisMoney="{basis}"
        costBasisPrice="{basis/qty}" markPrice="{price}"/></OpenPositions>
    <ConversionRates><ConversionRate fromCurrency="CAD" toCurrency="USD" rate="1" reportDate="{day}"/></ConversionRates>
    <CashReport>{cash}</CashReport><Trades>{trades}</Trades><CashTransactions>{tx}</CashTransactions>
    <CorporateActions/><Transfers/></FlexStatement></FlexStatements></FlexQueryResponse>'''

def history(files,apply=False,status=200,env='test'):
    return request('/api/flex/history',dict(documents=files,apply=apply),
                   headers={'X-Reach-Environment':env},expected=status)
h1,h2=history_xml(),history_xml(True)
hbefore=request('/api/data')['counts']
history([h1,h2],True,403,'user')
request('/api/import/flex',h1.encode(),raw=True,expected=400)
for invalid in ([h2],[h1,h1],[h1,h2.replace('TEST_HISTORY','TEST_SECOND')],
                [h1.replace('TEST_HISTORY','U0000000')],['<!DOCTYPE x>'+h1],
                [h1,h2.replace('20261009','20261013')],[h1,h2.replace('endingCash="82"','endingCash="81"')],
                [h1,h2.replace('costBasisMoney="21"','costBasisMoney="22"')],
                [h1,h2.replace('<Transfers/>','<Transfers><Transfer/></Transfers>')],
                [h1,h2.replace('<CorporateActions/>','<CorporateActions><CorporateAction/></CorporateActions>')],
                [h1,h2.replace('dividendAccruals="1"','dividendAccruals="0"')],
                [h1.replace('rate="1"', 'rate="0"')],[h1.replace('commissions="-1"','commissions="0"')]):
    history(invalid,True,400)
preview=history([h2,h1])
check(not preview['applied'] and request('/api/data')['counts']==hbefore,
      'daily preview and rejected mixed, partial or inconsistent statements never write')
check((preview['position_checks'],preview['cash_checks'],preview['commission_currency_adjustments'])==(2,4,1),
      'daily coverage and independently matched commission currency')
near(preview['computed_twr'], D(167)/150-1,'opening deposit, posted cash and dividend accrual in verified TWR')
check(history([h1,h2],True)['inserted']>0 and history([h2,h1],True)['inserted']==0,
      'atomic Flex history import independent of file order and idempotent')
history([h1],True,400)
review=request('/api/flex/review?as_of=2026-10-09')
check(request('/api/flex/review?as_of=2026-10-08')=={} and len(review['daily'])==2,
      'completed history review respects analysis date')
holding=review['positions'][0]
check(holding['specific_lot'] and holding['fifo_cost']==31 and holding['broker_cost']==21 and
      holding['trade_cost']==21 and review['summary']['open_fifo_differences']==1,
      'same-second order and specific-lot cost stay distinct from FIFO')
after=request('/api/export')
check('FlexQueryResponse' not in json.dumps(after['raw_sources']),'Flex source receipts omit personal XML')
check(len([x for x in after['cashflows'] if x.get('account')=='TEST_HISTORY' and x['kind']=='fx_transfer'])==2,
      'two FX legs retained as internal cash transfers')

# Account-specific attribution is independent of every other synthetic ledger in the cluster.
path='/api/flex/performance?as_of='
env={'X-Reach-Environment':'test'}
request(path+'2026-10-09',expected=400)
request(path+'2026-10-09',headers={'X-Reach-Environment':'user'},expected=403)
before=request('/api/data')
check(request(path+'2026-10-07',headers=env)=={},'no data before first closing statement')
early=request(path+'2026-10-08',headers=env)
check(len(early['daily'])==1 and early['periods'][0]['closing']==158 and
      early['periods'][0]['xirr']['issue']=='insufficient_dates','mid-receipt cutoff, no future NAV or XIRR')
analysis=request(path+'2026-10-15',headers=env)
p=analysis['periods'][0]
check(analysis['through']=='2026-10-09' and p['opening']==0 and p['closing']==167 and p['profit']==17
      and p['net_flow']==150 and 'TEST_HISTORY' not in json.dumps(analysis),
      'only the Flex account appears, capped at its last close with no account ID')
check(p['payments']==[dict(date='2026-10-08',amount=-150),dict(date='2026-10-09',amount=167)] and
      p['short_window'],'internal trades and FX excluded from investor payments')
check(abs((1+p['xirr']['annualized'])**(1/365)-167/150)<1e-10,'ACT/365 IRR recovers final NAV')
costs=p['costs']
check(costs['conversions']==1 and costs['fx_value']==100 and costs['fx_fees']==1 and
      costs['stock_value']==85 and costs['stock_fees']==3 and costs['commissions']==4 and
      costs['buys']==2 and costs['sells']==1 and p['pre_commission_profit']==21,
      'commission split, stock turnover and one-sided FX notional')
near(costs['stock_bps'],D(30000)/85,'weighted commission bps')
check(costs['size_bands'][0]['count']==3 and costs['at_least_100bps']==3 and
      sum(b['fees'] for b in costs['size_bands'])==costs['stock_fees'],'size bands reconcile to execution totals')
parts={x['key']:x for x in p['attribution']}
check(parts['stock_price']['pnl']==20 and parts['stock_commission']['pnl']==-3 and
      parts['fx_commission']['pnl']==-1 and parts['accrual']['pnl']==1 and
      p['assets'][0]['net']==17 and p['months'][0]['pnl']==17,'cash, stock, accrual and fees reconcile')
near(sum(x['contribution'] for x in parts.values()),D(17)/150,'linked contributions match TWR')
check(request('/api/data')==before,'analysis does not write or import')

# Continue the disposable fixture with marked positions, large flows and weekends.
# The opening two days and their receipt are retained for as-of regression tests.
def extend_synthetic():
    documents=[h1,h2]
    import xml.etree.ElementTree as ET
    opening,usd=167,82
    dates=[dt.date(2026,10,12)+dt.timedelta(days=i) for i in range(51)]
    last=dates[-1]
    for i,day in enumerate(x for x in dates if x.weekday()<5):
        key=day.strftime("%Y%m%d")
        root=ET.fromstring(h2.replace("20261009",key))
        root.find(".//Trades").clear()
        flow={6:-60,18:70,27:5}.get(i,0)
        if flow:
            ET.SubElement(root.find(".//CashTransactions"),"CashTransaction",currency="USD",
                          transactionID=str(i+201),type="Deposits/Withdrawals",
                          dateTime=key+";110000",reportDate=key,amount=str(flow))
        row=root.find('.//CashReportCurrency[@currency="USD"]')
        row.attrib.update(startingCash=str(usd),endingCash=str(usd+flow),commissions="0")
        usd+=flow
        price=35+round(7*math.sin(i/4))+i//3-(13 if 6<=i<=10 else 0)
        closing=usd+49+price+1
        root.find('.//OpenPosition').attrib.update(positionValue=str(price),markPrice=str(price))
        root.find('.//EquitySummaryByReportDateInBase').attrib.update(
            cash=str(usd+49),stock=str(price),total=str(closing))
        root.find('.//ChangeInNAV').attrib.update(
            depositsWithdrawals=str(flow),startingValue=str(opening),endingValue=str(closing),
            twr=str((D(closing)/(opening+flow)-1)*100))
        opening=closing
        documents.append(ET.tostring(root,encoding="unicode"))
    return documents,last.isoformat()
fixtures,last=extend_synthetic()
combined='<FlexQueryResponse type="AF"><FlexStatements>'+''.join(
    row.split('<FlexStatements>')[1].split('</FlexStatements>')[0] for row in fixtures
    )+'</FlexStatements></FlexQueryResponse>'
check(history([combined],True)['inserted']>0,'synthetic Flex extension with large deposits and withdrawals')
before=request('/api/data')
riskpath='/api/flex/risk?as_of='
request(riskpath+last,expected=400)
request(riskpath+last,headers={'X-Reach-Environment':'user'},expected=403)
for suffix in ['&benchmark=OTHER','&rate=SP500','&flow_pct=0','&flow_pct=21&flow_pct=45','&symbol=X']:
    request(riskpath+last+suffix,headers=env,expected=400)
check(request('/api/benchmarks/refresh',{},headers=env,expected=400).get('error','').startswith('Public fetch disabled'),
      'test workspace refuses external reference refresh')
request('/api/benchmarks/refresh',{},headers=env,authenticated=False,expected=403)
request('/api/benchmarks/refresh',{'account':'TEST_HISTORY'},headers=env,expected=400)
check(request(riskpath+'2026-10-07',headers=env)=={},'no risk data before inception')
risk=request(riskpath+'2026-12-03',headers=env)
period=risk['periods'][0]
check(risk['through']==last and risk['benchmark']['through']==last and
      risk['rate']['through']==last and 'TEST_HISTORY' not in json.dumps(risk),
      'reference, rate and account stop at the actual closing date')
check(period['actual']['count']==len(fixtures) and period['actual']['sharpe'] is not None and
      period['actual']['sortino'] is not None and period['actual']['max_drawdown']<0,
      'risk metrics across every broker close')
near(sum(x['variance_share'] for x in period['curve']),1,'daily contributions sum to full variance')
check(period['flows']['large_withdrawals']==period['flows']['large_deposits']==1 and
      len(period['flows']['events'])==4 and period['flows']['end_flow']['twr']!=period['actual']['twr'],
      'flows, initial funding, threshold and timing sensitivity')
check(period['costs']['paid']==4 and len(period['costs']['events'])==2 and period['costs']['sensitivity']>0,
      'commissions and daily add-back scenario')
near(period['costs']['linked'],-D(4)/150,'commission linkage matches attributed dollars')
check(period['comparison']['start']=='2026-10-08' and period['comparison']['count']==len(fixtures)-1,
      'match from initial close and exclude initial return')
check(period['curve'][0]['hurdle']>0 and period['curve'][1]['hurdle']>0,
      'pre-existing Treasury rate used')
alt=request(riskpath+last+'&benchmark=SP500&rate=ZERO&flow_pct=99',headers=env)
other=alt['periods'][0]
check(alt['rate']['id']=='ZERO' and other['actual']['hurdle_return']==0 and
      other['flows']['large_deposits']==0 and other['comparison']['issue']=='invalid_cache' and
      other['actual']['twr']==period['actual']['twr'],'foreign cache rejected and no hidden fallback')
cut=request(riskpath+'2026-10-08',headers=env)['periods'][0]
check(cut['actual']['count']==1 and cut['actual']['sharpe'] is None and
      cut['comparison']['issue']=='insufficient_overlap','as-of risk excludes future data')
check(request('/api/data')==before,'read-only benchmark and risk calculations leave imports unchanged')

strategy='/api/flex/strategy'
labelpath=strategy+'/label'
def split(dim='strategy', suffix='', date=last):
    return request(f'{strategy}?as_of={date}&dimension={dim}&window=20'+suffix,headers=env)
request(strategy,expected=400)
request(strategy,headers={'X-Reach-Environment':'user'},expected=403)
for bad in ['?window=3','?window=20&window=20','?window=20&window=60','?period=2039','?dimension=other','?owner=TEST_HISTORY']:
    request(strategy+bad,headers=env,expected=400)
check(split(date='2026-10-07')=={},'strategy view unavailable before funding')
view=split()
check('TEST_HISTORY' not in json.dumps(view) and view['unassigned']==2 and view['specific_sales']==1 and
      view['purchases'][0]['key']=='buy:9' and view['purchases'][0]['remaining']==0 and
      view['sales'][0]['days']==1,'no account ID, FIFO execution order and explicit selected-lot limitation')
check(view['rolling'][18]['sharpe'] is None and view['rolling'][19]['sharpe'] is not None and
      view['rolling'][19]['beta'] is None and view['rolling'][20]['beta'] is not None,
      'complete rolling windows only, initial portfolio interval excluded for beta')
check(all(x['beta'] is None for x in split(suffix='&benchmark=SP500')['rolling']),
      'no rolling beta on wrong reference workspace')
check(split(date='2026-10-08')['sales']==[] and len(split(date='2026-10-08')['rolling'])==1,
      'no future exits or returns in earlier strategy view')
check(view['matrix'][0][0]['n']==len(fixtures) and view['matrix'][1][0]=={'n':0,'r':None},
      'no stock exposure imputed to cash')
for dim in ('strategy','currency','country','sector','industry','instrument','holding'):
    doc=split(dim)
    near(sum(x['profit'] for x in doc['groups']),doc['profit'],dim+' net profit reconciliation')
    near(sum(x['linked'] for x in doc['groups']),doc['twr'],dim+' linked return reconciliation')
    near(sum(x['risk_share'] for x in doc['groups']),1,dim+' risk reconciliation')
    near(sum(x['risk_ex_shock'] for x in doc['groups']),1,dim+' risk sensitivity reconciliation')
    near(doc['influential']['variance_share'],max(x['variance_share'] for x in period['curve']),dim+' largest variance date')
    near(sum(x['vol_contribution'] for x in doc['groups']),doc['volatility'],dim+' annual volatility reconciliation')
check({x['name'] for x in split('holding')['groups']}=={'0–6 天','7–29 天','30–89 天','现金与账户项目'},
      'age changes as of each mark, no hindsight')
check(split('industry')['groups'][0]['name']=='Synthetic Industry' and split('country')['groups'][0]['name']=='ZZ',
      'only the dedicated synthetic metadata is loaded')
def change(key,tag,doc=view,**kw):
    return request(labelpath,dict(as_of=last,key=key,label=tag,revision=doc['revision']),headers=env,**kw)
change('ibkr:7777','模拟长期',authenticated=False,expected=403)
request(labelpath,{},expected=400)
request(labelpath,{},headers={'X-Reach-Environment':'user'},expected=403)
for key,tag in [('buy:12','sale'),('ibkr:7778','unknown'),('buy:9','bad\nname'),('buy:9','未分配'),
                ('buy:9','x'*97),('buy:9',' TEST'),('buy:9','TEST_HISTORY')]:
    change(key,tag,expected=400)
check(change('ibkr:7777','模拟长期')['saved'] and split()['unassigned']==0,'set strategy at instrument level')
change('buy:9','stale',expected=400)
change('buy:9','模拟短期',split())
tagged=split()
by={r['name']:r for r in tagged['groups']}
check(set(by)=={'模拟长期','模拟短期','现金与账户项目'} and by['模拟短期']['active_days']==2 and
      tagged['sales'][0]['strategy']=='模拟短期','batch tag overrides instrument through sale')
near(by['模拟短期']['profit'],13,'sold lot profit follows batch tag with both commissions')
near(by['模拟短期']['fees'],2,'purchase and sale commissions for the closed lot')
check(by['模拟长期']['rolling'][-1]['sharpe'] is not None and not by['模拟短期']['rolling'],
      'stock rolling analysis requires sufficient holding history')
check(tagged['matrix'][0][1]['n']==2 and tagged['matrix'][0][1]==tagged['matrix'][1][0] and
      tagged['contribution_matrix'][0][1]['n']==len(fixtures),'pairwise active and contribution correlations differ in sample')
change('buy:9','',tagged)
check(split()['purchases'][0]['strategy']=='模拟长期','clear lot override and inherit stock label')
change('ibkr:7777','',split())
check(split()['groups']==view['groups'] and request('/api/data')==before,
      'reversible local labels leave original imports and reconciliation intact')

# Entirely local and read-only. Distinguish the policy index, market return,
# frozen stock sleeve, account currency, trade effects, and fixed-quantity shocks.
drivers='/api/flex/drivers'
def project(body=None,expected=200,day=last):
    return request(drivers,{'as_of':day,**(body or {})},headers=env,expected=expected)
request(drivers,{'as_of':last},expected=400)
request(drivers,{'as_of':last},headers=env,authenticated=False,expected=403)
request(drivers,{'as_of':last},headers={'X-Reach-Environment':'user'},expected=403)
request(drivers+'?as_of='+last,{'as_of':last},headers=env,expected=400)
for invalid in [{'period':'2099'},{'equity_pct':-1},{'equity_pct':101},{'equity_pct':3.5},{'rate':'ZERO'},
                {'scenario':{'equity':-1.1}},{'scenario':{'currencies':{'USD':-.1}}},
                {'scenario':{'sectors':{'missing':-.2}}},{'scenario':{'fx':-1}},
                {'scenario':{'instruments':{'ibkr:9999':.08}}},{'scenario':{'fx':'-0.1'}},
                {'scenario':{'equity':True}},{'scenario':{'currencies':{'EUR':-.05}}}]:
    project(invalid,400)
check(project(day='2026-10-07')=={},'no driver data before the first receipt')
day1=project(day='2026-10-08')
check(day1['brinson']['issue']=='no_common_closes' and day1['factors']['account']['issue']=='short_sample'
      and day1['stress']['nav']==158 and len(day1['stress']['scenarios'])==4,
      'inception has a known stress snapshot but no fabricated prior weights or regression')
drivers_view=project()
b=drivers_view['brinson']
f=drivers_view['factors']
check('TEST_HISTORY' not in json.dumps(drivers_view) and drivers_view['end']==last and not b['issue']
      and b['anchor']=='2026-10-08' and b['count']==len(fixtures)-1,
      'driver view omits owner, respects common closes and excludes first funding')
near(sum(drivers_view['linked'].values()),drivers_view['twr'],'absolute account contribution bridge')
near(b['global'],period['comparison']['market']['twr'],'global return matches risk comparison')
near(b['portfolio'],period['comparison']['portfolio']['twr'],'same-date portfolio reference')
near(sum(b['bridge'].values()),b['portfolio']-b['global'],'full relative attribution link')
near(sum(b['effects'].values())+sum(b['extras'].values()),b['policy_active'],'Brinson plus explicit account effects')
sensitivity=b['sensitivity']
filtered=[x for x in b['curve'] if x['date']!=sensitivity['excluded']]
for key in ('portfolio','global','policy'):
    growth=1
    for x in filtered:growth*=1+x[key+'_return']
    near(growth-1,sensitivity[key],'same excluded date in '+key)
near(sum(sensitivity['effects'].values())+sum(sensitivity['extras'].values()),sensitivity['policy_active'],'relinked policy after one exclusion')
near(sum(sensitivity['bridge'].values()),sensitivity['global_active'],'relinked market after one exclusion')
near(sum(x['total'] for x in b['sectors']),sum(b['effects'].values()),'sector contribution details reconcile')
near(sum(x['weight'] for x in b['sectors']),1,'opening weights including cash')
near(sum(x['target'] for x in b['sectors']),1,'policy weights include cash')
near(drivers_view['daily'][1]['carry_return'],D(35)/D('30.5')-1,'partial exit frozen quantity return')
check(b['curve'][0]['bridge']['fees']<0 and b['curve'][0]['bridge']['income']>0,
      'account commission and accrual separate from security selection')
check(f['account']['count']==len(fixtures) and f['stocks']['count']==len(fixtures)-1 and
      f['sensitivity']['count']==len(fixtures)-1 and not f['account']['issue'],
      'day-matched factor counts for account, stock sleeve and sensitivity')
for name in ['account','stocks','sensitivity']:
    fit=f[name]
    near(sum(x['linked']for x in fit['coefficients'])+fit['rf']+fit['residual'],fit['return'],
         name+' linked style effects')
alt=project({'equity_pct':60,'scenario':{'equity':-.1,'fx':-.05,'sectors':{'Information Technology':-.21},
          'instruments':{'ibkr:7777':-.35},'currencies':{'CAD':-.08}}})
other=alt['brinson']
check(other['global']==b['global'] and other['policy']!=b['policy'] and other['bridge']==b['bridge'] and
      alt['factors']==f,'alternative equity policy only affects policy comparisons')
near(next(x for x in other['sectors'] if x['sector']=='cash')['target'],.4,'remaining policy weight is cash')
stress_view=alt['stress']
custom=stress_view['scenarios'][-1]
check(custom['rows'][0]['price_shock']==-.35 and custom['rows'][0]['fx_shock']==0,
      'individual override replaces sector and global shocks')
near(custom['fx'],-.08*49,'non-USD cash FX only')
for item in stress_view['scenarios']:
    near(sum(x['change']for x in item['rows']),item['pnl'],item['code']+' position and cash revaluation')
    near(item['pnl']+stress_view['nav'],item['after'],item['code']+' NAV bridge')
check(project()==drivers_view and request('/api/data')==before,'scenarios and alternative policy never mutate the ledger or base case')

# Risk budget requests are read-only and use generated positions and reference data.
endpoint='/api/flex/budget'
def budget(config=None,day=last,expected=200):
    return request(endpoint,dict(as_of=day,**(config or {})),headers=env,expected=expected)
request(endpoint,{'as_of':last},expected=400)
request(endpoint,{'as_of':last},headers=env,authenticated=False,expected=403)
request(endpoint,{'as_of':last},headers={'X-Reach-Environment':'user'},expected=403)
request(endpoint+'?account=TEST_HISTORY',{'as_of':last},headers=env,expected=400)
for args_bad in [{'window':20},{'window':30.1},{'confidence_bp':99},{'period':'1999'},
                 {'targets':{'wrong':1}},{'limits':{'es':-1}},{'joint':{'account':'other'}},
                 {'joint':{'margin':{}}},{'dimension':'other'},{'joint':{'shock':{'fx':-1}}},
                 {'basis':'snapshot','targets':{'foreign':1}},{'account':'TEST_HISTORY'}]:
    budget(args_bad,expected=400)
check(budget(day='2026-10-07')=={},'no budget before funding')
first=budget(day='2026-10-08')
check(first['history']['selected']['var'] is None and first['snapshot']['count']==0
      and not first['rolling']['account']['valid'],'no manufactured tail or factor window at funding')
baseline=budget()
check('TEST_HISTORY' not in json.dumps(baseline) and baseline['history']['count']==len(fixtures)
      and baseline['snapshot']['count']==len(fixtures)-1,'budget owner isolation, exact daily proxies')
check(baseline['joint']['margin_source']=='unavailable' and baseline['joint']['option_source']=='none'
      and baseline['joint']['scenarios'][-1]['margin'] is None,'no implied options or margin')
near(baseline['joint']['scenarios'][-1]['pnl'],stress_view['scenarios'][2]['pnl'],'joint no-option base matches existing combined shock')
for basis in ('history','snapshot'):
    m=baseline[basis]
    check(m['levels'][0]['es']>=m['levels'][0]['var'] and m['levels'][1]['es'] is None,
          basis+' empirical tail availability')
    near(sum(x['vol_share']for x in m['groups']),1,basis+' volatility allocation')
    near(sum(x['es_contribution']for x in m['groups']),m['selected']['es'],basis+' ES allocation')
    near(sum(x['weight']for x in m['tail_days']),1,basis+' normalized tail weights')
    near(sum(x['target']for x in m['groups']),1,basis+' equal default')
    check(m['selected']['es_usd'] is not None and m['influence']['excluded'] in [x['date'] for x in drivers_view['daily']],
          basis+' influential date and amount scaling')
    keys=[x['key']for x in m['groups']]
    req={k:int(i==0)for i,k in enumerate(keys)}
    changed=budget({'basis':basis,'targets':req,'limits':{'es':.001}})
    near(changed[basis]['groups'][0]['target'],1,basis+' custom risk target')
    check(changed[basis]['limits']['es']['breach'] and changed[basis]['policy']=='manual',
          basis+' one-day ES limit')
option={'underlying':'ibkr:7777','right':'put','days':90,'strike':50,'volatility':.3,
        'rate':.04,'yield':.01,'contracts':1,'multiplier':1}
assumptions={'equity_loan':197,'initial':110,'maintenance':95,'option_initial':10,
             'option_maintenance':5,'collateral_fraction':0}
for bad_leg in [dict(option,spot=12),dict(option,contracts=0),dict(option,underlying='ibkr:1'),
                dict(option,days=6),dict(option,style='American')]:
    budget({'joint':{'options':[bad_leg],'shock':{'days':7}}},expected=400)
chosen=budget({'window':30,'dimension':'currency','joint':{'options':[option],'margin':assumptions,
              'shock':{'equity':-.2,'fx':-.1,'vol_shift':.15,'rate_shift':.01,'days':7,'margin_change':.4}}})
fit=chosen['rolling']['account']
check(fit['valid']==len(fixtures)-29 and fit['curve'][29]['from']==chosen['start']
      and 'Mkt-RF' not in fit['curve'][28] and fit['last']['to']==last,'trailing factor dates and look-ahead guard')
last_fit=budget({'window':30},day=drivers_view['daily'][29]['date'])
check(last_fit['rolling']['account']['curve'][-1]==fit['curve'][29],'same rolling estimate after truncation')
check(chosen['rolling']['stocks']['valid']==len(fixtures)-30,'no initial funding exposure in stock regression')
joint=chosen['joint']
z=joint['scenarios'][-1]
near(z['legs'][0]['pnl'],z['option_pnl'],'revaluation leg totals')
near(z['pnl']+chosen['nav'],z['after'],'new option financed at fair value')
near(z['margin']['maintenance'],140,'maintenance uplift includes rider')
near(z['margin']['excess'],197+z['stock_pnl']+z['fx_pnl']-z['premium']-140,'collateral is independent of NAV')
near(z['option_pnl'],z['approximation']+z['residual'],'Greek terms and repricing residual')
check(joint['margin_source']=='manual' and joint['option_source']=='hypothetical','no broker claim on scenario values')
check(budget()==baseline and request('/api/data')==before,'risk settings do not alter any user or sample rows')

report={'ok':True,'checks':len(checks),'passed':checks,'scope':'Disposable synthetic DB; no real IBKR account or external data fetched'}
if args.report:Path(args.report).write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report,indent=2))

for asset in ['index.html','app.js','release.js','gateway-session.js','style.css']:
    with open_local(args.url+'/'+asset) as response:
        assert response.read()==(root/'frontend'/asset).read_bytes(),asset
        assert response.headers['Cache-Control']=='no-store'
print('5 embedded frontend assets served byte-for-byte with no frontend directory')
