#!/usr/bin/env python3
"""Local read-only diagnostic. No configuration edits, account identifiers or quotes in output."""
import argparse
import json
import re
import sys
import time
import urllib.error
import urllib.request


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8788)
    parser.add_argument("--verify", action="store_true", help="Read IBM, historical bars and the first account's margin summary")
    parser.add_argument("--connect-market", action="store_true", help="Request a non-competing brokerage session after SSO")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("Invalid port")
    base = f"http://127.0.0.1:{args.port}/api/"
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    headers = {"X-Reach-Environment": "user", "Content-Type": "application/json"}

    def call(path, body=None):
        req = urllib.request.Request(base + path, headers=headers,
                                     data=json.dumps(body).encode() if body is not None else None)
        try:
            with client.open(req, timeout=65) as r:
                return json.load(r)
        except urllib.error.HTTPError as error:
            raw = error.read(4096).decode("utf-8", "ignore")
            upstream = re.search(r"HTTP (\d{3})", raw)
            print(path, "HTTP", error.code, "upstream", upstream[1] if upstream else "unknown",
                  "TLS" if "certificate" in raw else "", flush=True)
            raise SystemExit(2) from None
        except (OSError, ValueError):
            raise SystemExit(path + " unavailable or invalid response") from None

    health = call("health")
    if (health.get("environment") != "user" or health.get("trading_enabled") is not False
            or health.get("api_revision", 0) < 3):
        raise SystemExit("Expected a current read-only user service")
    session = call("session")
    if session.get("environment") != "user" or not session.get("token"):
        raise SystemExit("Wrong workspace")
    headers["X-Reach-Token"] = session["token"]
    settings = call("ibkr/settings")
    if not settings.get("configured") or settings.get("port") == 5001:
        raise SystemExit("Configure this device's real Gateway first")

    def status():
        s = call("ibkr/connection", {})
        print(json.dumps({key: s.get(key) for key in ("login_required","sso_valid", "authenticated", "connected",
                         "competing", "initializing", "market_ready", "checked_at_ms")}), flush=True)
        return s

    s = status()
    if args.connect_market and not s["market_ready"] and not s["competing"] and s["sso_valid"] is True:
        if not s["initializing"] and not s["authenticated"]:
            call("ibkr/connect-market", {})
        for _ in range(6):
            time.sleep(5)
            s = status()
            if s["market_ready"] or s["competing"]:
                break
    if not args.verify:
        return 0 if s["market_ready"] else 3
    if not s["market_ready"]:
        raise SystemExit("Market not ready")
    failed = []
    def verify(path, body):
        try:
            return call("ibkr/" + path, body)
        except SystemExit as error:
            if error.code != 2:
                print(error.code)
            failed.append(path)
            return None

    rows = verify("search", {"query": "IBM", "by_name": False}) or []
    match = next((r for r in rows if r.get("symbol") == "IBM" and "NYSE" in
                  (r.get("companyHeader") or "").upper() and "STK" in r.get("sections", [])), None)
    if not match:
        match = next((r for r in rows if r.get("symbol") == "IBM" and str(r.get("conid")) == "8314"), None)
    print("search_matches", len(rows), "IBM_US", bool(match), flush=True)
    if match:
        key = {"conid": match["conid"]}
        detail = verify("detail", key) or {}
        valid = (detail.get("symbol") == "IBM" and detail.get("currency") == "USD"
                 and detail.get("instrument_type", detail.get("secType")) == "STK")
        print("detail_verified", valid, flush=True)
        if valid and verify("prepare", {}):
            snapshot = verify("snapshot", key) or {}
            if snapshot.get("pending"):
                time.sleep(3)
                snapshot = verify("snapshot", key) or {}
            count = sum(x.get("value") is not None for x in snapshot.get("fields", []))
            print("snapshot_fields", count, "pending", snapshot.get("pending"), flush=True)
            if not count or snapshot.get("pending"):
                failed.append("no snapshot values")
        elif not valid:
            failed.append("contract identity")
        else:
            failed.append("prepare")
        if valid:
            history = verify("history", key) or {}
            print("daily_bars", len(history.get("bars", [])), flush=True)
            if not history.get("bars"):
                failed.append("no bars")
    else:
        failed.append("IBM lookup")
    accounts = verify("accounts", {}) or []
    print("account_discovered", bool(accounts), flush=True)
    if accounts:
        report = verify("margin", {"account": accounts[0]["id"]}) or {}
        count = sum(v.get("value") is not None for v in report.get("fields", []))
        print("margin_fields", count, "ratio_available", report.get("liquidity_ratio") is not None)
        if not count or report.get("account") != accounts[0]["id"]:
            failed.append("summary")
    else:
        failed.append("no accounts")
    if failed:
        print("incomplete", sorted(set(failed)))
        return 4
    return 0


if __name__ == "__main__":
    sys.exit(main())
