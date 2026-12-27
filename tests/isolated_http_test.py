"""Verify that every integration entry point refuses a simulated user instance before writes."""
import json
import subprocess
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path


class Fixture(BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.requests.append((self.command, self.path))
        self.send_response(200)
        self.end_headers()
        self.wfile.write(json.dumps({"environment": "user", "token": "fixture"}).encode())

    do_POST = do_GET

    def log_message(self, *args):
        pass


class GuardTest(unittest.TestCase):
    def test_clients(self):
        with HTTPServer(("127.0.0.1", 0), Fixture) as server, tempfile.TemporaryDirectory() as tmp:
            target = f"http://127.0.0.1:{server.server_port}"
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                for script in ("integration.py", "release_integration.py", "live_smoke.py", "ibkr_gateway_test.py"):
                    for optimized in (False, True):
                        with self.subTest(script=script, optimized=optimized):
                            server.requests = []
                            args = [sys.executable, "-B", "-E"]
                            if optimized:
                                args.append("-O")
                            args.extend([Path(__file__).with_name(script), "--url", target])
                            if script == "ibkr_gateway_test.py":
                                args.extend(["--fixture-dir", tmp])
                            run = subprocess.run(args, text=True, capture_output=True, timeout=10)
                            self.assertNotEqual(run.returncode, 0)
                            self.assertIn("assertions enabled" if optimized else "Refusing to run", run.stderr)
                            self.assertEqual(server.requests, [] if optimized else [("GET", "/api/session")])
            finally:
                server.shutdown()
                thread.join()


if __name__ == "__main__":
    unittest.main()
