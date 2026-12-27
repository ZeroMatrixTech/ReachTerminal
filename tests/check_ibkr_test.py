"""Exercise the local diagnostic with an in-memory transport, never a real service."""
import contextlib
import io
import json
import runpy
import sys
import unittest
import urllib.error
from pathlib import Path
from unittest.mock import patch


main = runpy.run_path(str(Path(__file__).resolve().parents[1] / "scripts/check-ibkr.py"))["main"]


class DiagnosticTest(unittest.TestCase):
    def setUp(self):
        self.calls = []
        self.session = dict(sso_valid=True, market_ready=True, authenticated=True, connected=True,
                            initializing=False, competing=False, login_required=False)
        self.replies = {
            "health": dict(environment="user", trading_enabled=False, api_revision=3),
            "session": dict(environment="user", token="synthetic-token"),
            "ibkr/settings": dict(configured=True, port=5000),
            "ibkr/connection": self.session,
            "ibkr/search": [dict(symbol="IBM", conid="8314")],
            "ibkr/detail": dict(symbol="IBM", currency="USD", instrument_type="STK"),
            "ibkr/prepare": dict(ready=True),
            "ibkr/snapshot": dict(pending=False, fields=[dict(value="synthetic-quote")]),
            "ibkr/history": dict(bars=[dict(close="synthetic-close")]),
            "ibkr/accounts": [dict(id="synthetic-account")],
            "ibkr/margin": dict(account="synthetic-account", fields=[dict(value="synthetic-margin")],
                                liquidity_ratio="synthetic-ratio"),
        }

    def open(self, request, timeout):
        self.assertEqual(request.host, "127.0.0.1:8788")
        self.assertEqual(request.get_header("X-reach-environment"), "user")
        path = request.selector.removeprefix("/api/")
        self.calls.append(path)
        if path.startswith("ibkr/"):
            self.assertEqual(request.get_header("X-reach-token"), "synthetic-token")
        if path == "ibkr/margin":
            self.assertEqual(json.loads(request.data), {"account": "synthetic-account"})
        reply = self.replies[path]
        if isinstance(reply, Exception):
            raise reply
        return io.BytesIO(json.dumps(reply).encode())

    def invoke(self, *args):
        buf = io.StringIO()
        with patch.object(sys, "argv", ["check-ibkr.py", *args]), \
                patch("urllib.request.build_opener", return_value=self), \
                contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
            try:
                status = main()
            except SystemExit as error:
                status = error.code
        output = buf.getvalue()
        self.assertNotIn("synthetic-", output + str(status))
        return status, output

    def test_ready_and_redacted(self):
        code, output = self.invoke("--verify")
        self.assertEqual(code, 0)
        self.assertIn("snapshot_fields 1", output)
        self.assertIn("margin_fields 1", output)
        self.assertEqual(self.calls, list(self.replies))

    def test_status_only_and_competing(self):
        self.session.update(market_ready=False, authenticated=False, competing=True)
        self.assertEqual(self.invoke("--connect-market")[0], 3)
        self.assertEqual(self.calls, list(self.replies)[:4])

    def test_login_required(self):
        self.session.update(market_ready=False, authenticated=False, login_required=True, sso_valid=None)
        self.assertNotEqual(self.invoke("--verify", "--connect-market")[0], 0)
        self.assertEqual(self.calls, list(self.replies)[:4])

    def test_refuse_test_gateway(self):
        self.replies["ibkr/settings"]["port"] = 5001
        self.assertNotEqual(self.invoke("--verify")[0], 0)
        self.assertEqual(self.calls, list(self.replies)[:3])

    def test_upstream_error_redacted(self):
        self.replies["ibkr/margin"] = urllib.error.HTTPError(
            "http://127.0.0.1:8788/api/ibkr/margin", 400, "bad request", {},
            io.BytesIO(b"HTTP 401 synthetic-private-details"))
        status, output = self.invoke("--verify")
        self.assertEqual(status, 4)
        self.assertIn("upstream 401", output)


if __name__ == "__main__":
    unittest.main()
