"""Synthetic-only tests. No input files or network required."""
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import strategy_metadata as meta

TRADE = dict(symbol='XYZ', currency='USD', isin='EXAMPLE', cusip='SYNTH', subCategory='ADR',
             description='EXAMPLE CO')
REFERENCE = dict(symbol='XYZ', currency='USD', isin='EXAMPLE', cusip='SYNTH', name='Example company',
                 sector='Synthetic Sector', industry='Example Industry')
XML = b"""<FlexQueryResponse type="AF"><FlexStatement accountId="TEST_STRATEGY"
 fromDate="20240301" toDate="20240301">
 <Trade reportDate="20240301" tradeID="1" dateTime="20240301;112233" assetCategory="STK"
  issuerCountryCode="ZZ" symbol="XYZ" isin="EXAMPLE" currency="USD" conid="90" levelOfDetail="EXECUTION"/>
 <CashTransaction reportDate="20240301" transactionID="13" amount="-0.5" conid="90" actionID="77"
  type="Withholding Tax" currency="USD"/>
 <CashTransaction reportDate="20240301" transactionID="14" amount="2" conid="90" actionID="77"
  type="Dividends" currency="USD" exDate="20240228"/>
 </FlexStatement></FlexQueryResponse>"""


class StrategyMetadata(unittest.TestCase):
    def test_exact_or_unambiguous(self):
        self.assertEqual(meta.classify(TRADE, {'USD': [REFERENCE]})[-1], 'isin')
        self.assertEqual(meta.classify(TRADE, {'USD': [REFERENCE, dict(REFERENCE, sector='Other')]})[-1], 'unknown')
        self.assertEqual(meta.classify(dict(TRADE, subCategory='ETF'), {})[-1], 'fund')
        refs = {'USD': [dict(REFERENCE, isin='ANOTHER')]}
        self.assertEqual(meta.classify(TRADE, refs)[-1], 'adr_cusip')
        for change in (dict(symbol='OTHER'), dict(subCategory='COMMON'), dict(cusip=''),
                       dict(currency='EUR'), dict(description='OTHER EXAMPLE')):
            self.assertEqual(meta.classify(dict(TRADE, **change), refs)[-1], 'unknown')

    def test_local_join(self):
        doc = meta.build([XML], [REFERENCE], '2024-03-01', 'test')
        self.assertEqual(doc['instruments']['ibkr:90']['country'], 'ZZ')
        self.assertEqual(doc['cash']['13']['ex'], '2024-02-28')
        self.assertNotIn('TEST_STRATEGY', str(doc))
        self.assertNotIn('labels', doc)
        self.assertNotIn('XYZ', str(doc['cash']))

    def test_fx_before_first_holding(self):
        rate = b'<ConversionRate reportDate="20240301" fromCurrency="CAD" toCurrency="USD" rate=".72"/>'
        foreign = rate.replace(b'CAD', b'EUR')
        cash = b'<CashReportCurrency currency="CAD"/>'
        def build(extra):
            return meta.build([XML.replace(b'</FlexStatement>', extra+b'</FlexStatement>')], [], '2024-03-01', 'test')
        self.assertEqual(build(rate+foreign+cash)['historical_fx'], {'CAD': {'2024-03-01': .72}})
        self.assertEqual(build(rate+foreign.replace(b'.72', b'-1')+cash)['historical_fx'], {'CAD': {'2024-03-01': .72}})
        for invalid in [rate+rate, rate.replace(b'.72', b'-1'), rate.replace(b'USD', b'GBP')]:
            with self.assertRaises(ValueError):
                build(invalid+cash)

    def test_reject_foreign_data(self):
        for inputs, mode in [([XML], 'user'), ([XML], 'demo'), ([XML, XML], 'test'),
                             ([XML.replace(b'TEST_STRATEGY', b'DU0000')], 'test'),
                             ([XML, XML.replace(b'TEST_STRATEGY', b'TEST_OTHER')], 'test'),
                             ([b'<!DOCTYPE nope>' + XML], 'test')]:
            with self.assertRaises(ValueError):
                meta.build(inputs, [], '2024-03-01', mode)


if __name__ == '__main__':
    unittest.main()
