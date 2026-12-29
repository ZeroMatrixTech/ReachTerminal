"""Reference parsing and cache isolation with generated samples only."""
import datetime as dt
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import driver_references as mod
from strategy_metadata import build

NOW = dt.date(2026, 1, 15)


def archive(content):
    result = io.BytesIO()
    with zipfile.ZipFile(result, 'w') as stream:
        stream.writestr('sample.csv', content)
    return result.getvalue()


class PublicInputs(unittest.TestCase):
    def test_exact_join_and_scale(self):
        cols = mod.STYLE
        style = archive("Information\n\n,Mkt-RF,SMB,HML,RMW,CMA,RF\r\n20250101 ,1.5,-.4,2,1,-1,.02\n"
                        "20250102,0.2,0.2,0.2,0.2,0.2,.01\n20250103,0,1,-99.99,2,1,.01\n")
        a = mod.factors(style, cols, NOW)
        b = mod.factors(archive(",WML\n20250101,0.6\n20250103,0.2\n"), ('WML',), NOW)
        self.assertEqual(mod.combine(a, b), {'2025-01-01': [.015, -.004, .02, .01, -.01, .006, .0002]})

    def test_reject_bad_observations(self):
        for s in (',WML\n20250101,NaN', ',WML\n20250101,1\n20250101,2', ',WML\n20300101,2',
                  ',WRONG\n20250101,1'):
            with self.assertRaises(ValueError):
                mod.factors(archive(s), ('WML',), NOW)
        with self.assertRaises(ValueError):
            mod.index(b'observation_date,X\n2025-01-01,-1', 'X', NOW)
        self.assertEqual(mod.index(b'observation_date,X\n2025-01-01,3\n2025-01-02,', 'X', NOW),
                         {'2025-01-01': 3})

    def test_atomic_refresh_and_separate_env(self):
        with patch.dict(os.environ, REACH_ENV='test'), patch.object(mod, 'download') as call:
            with self.assertRaises(ValueError):
                mod.main()
            call.assert_not_called()
        with tempfile.TemporaryDirectory() as folder:
            f = Path(folder) / 'prices.json'
            data = {(NOW - dt.timedelta(days=i)).isoformat(): 100. for i in range(501)}
            mod.publish(f, 'prices', {'SYNTH': data}, NOW)
            before = f.read_bytes()
            del data[NOW.isoformat()]
            with self.assertRaises(ValueError):
                mod.publish(f, 'prices', {'SYNTH': data}, NOW)
            self.assertEqual(before, f.read_bytes())
            self.assertFalse(f.stat().st_mode & 0o077)

    def test_exit_mark_only_from_statement(self):
        xml = b'''<FlexQueryResponse type="AF"><FlexStatement accountId="TEST_X"
          fromDate="20250101" toDate="20250101"><Trade reportDate="20250101" tradeID="1"
          dateTime="20250101;112233" assetCategory="STK" symbol="XYZ" currency="USD" conid="9"
          levelOfDetail="EXECUTION" tradePrice="9.5" quantity="-1" closePrice="11.5"/>
          </FlexStatement></FlexQueryResponse>'''
        doc = build([xml], [], NOW.isoformat(), 'test')
        self.assertEqual(doc['closes']['1']['close'], 11.5)
        self.assertEqual(build([xml.replace(b'closePrice="11.5"', b'')], [], NOW.isoformat(), 'test')['closes'], {})


if __name__ == '__main__':
    unittest.main()
