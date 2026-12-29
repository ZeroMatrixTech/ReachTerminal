"""Loopback-only test clients. Stop before any write, even with python -O."""
import json
import re
import sys
import urllib.request


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


_client = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())


def open_local(request, timeout=30):
    return _client.open(request, timeout=timeout)


def test_session(url):
    if sys.flags.optimize:
        raise SystemExit("Run isolated tests with assertions enabled")
    if not re.fullmatch(r"http://127\.0\.0\.1:[1-9][0-9]{0,4}", url):
        raise SystemExit("Use the disposable test service at http://127.0.0.1:PORT")
    with open_local(url + "/api/session") as response:
        session = json.load(response)
    if session.get("environment") != "test" or not session.get("token"):
        raise SystemExit("Refusing to run outside an isolated test workspace")
    return session
