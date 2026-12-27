#!/usr/bin/env python3
"""Preview or apply complete daily Activity Flex XML on a private ReachTerminal backend."""
import argparse
import json
from pathlib import Path
import re
import sys
import urllib.error
import urllib.request


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+", type=Path)
    parser.add_argument("--port", type=int, default=8788)
    parser.add_argument("--apply", action="store_true", help="Commit the verified history")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535 or len(args.files) > 32:
        parser.error("Use a valid local port and 1–32 XML files")
    base = f"http://127.0.0.1:{args.port}/api/"
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    headers = {"Content-Type": "application/json", "X-Reach-Environment": "user"}

    def call(path, body=None):
        request = urllib.request.Request(base + path, headers=headers, data=body)
        try:
            with client.open(request, timeout=90) as response:
                return json.load(response)
        except urllib.error.HTTPError as error:
            # Never include raw XML, broker identifiers or SQL diagnostics in logs.
            try:
                issue = json.loads(error.read(4096)).get("error", "")
            except (ValueError, AttributeError):
                issue = ""
            if not re.fullmatch(r"[a-zA-Z ,;/-]{4,145}(?: [0-9]{4}-[0-9]{2}-[0-9]{2})?", issue):
                issue = "check the file format, workspace and immutable record IDs"
            raise SystemExit(f"{path} HTTP {error.code} · {issue}") from None
        except (OSError, ValueError):
            raise SystemExit(path + " unavailable or invalid response") from None

    health = call("health")
    if (health.get("ok") is not True or health.get("environment") != "user"
            or health.get("trading_enabled") is not False or health.get("api_revision", 0) < 4):
        raise SystemExit("Requires a read-only user service with daily Flex support")
    session = call("session")
    if session.get("environment") != "user" or not session.get("token"):
        raise SystemExit("Workspace changed")
    headers["X-Reach-Token"] = session["token"]
    if call("data").get("demo_present") is not False:
        raise SystemExit("Cannot import into a workspace containing demo records")
    documents = []
    limit = 32 * 1024 * 1024
    left = limit
    for path in args.files:
        try:
            if not path.is_file() or path.is_symlink() or not 0 < path.stat().st_size <= left:
                raise SystemExit("Select regular XML files up to 32 MiB combined")
            with path.open("rb") as stream:
                raw = stream.read(left + 1)
            if len(raw) > left:
                raise SystemExit("Input file size changed")
            left -= len(raw)
            documents.append(raw.decode("utf-8-sig"))
        except (OSError, UnicodeError):
            raise SystemExit("Cannot read UTF-8 Flex XML") from None
    body = json.dumps(dict(documents=documents, apply=args.apply), ensure_ascii=False).encode()
    if len(body) > limit:
        raise SystemExit("Encoded request exceeds 32 MiB")
    result = call("flex/history", body)
    if result.get("applied") is not args.apply:
        raise SystemExit("Unexpected import status")
    print(json.dumps({k: result[k] for k in (
        "applied", "inserted", "duplicates", "from", "to", "days", "trades", "conversions",
        "cash_transactions", "currencies", "cash_checks", "position_checks", "positions",
        "commission_currency_adjustments", "specific_lot_sales", "open_fifo_differences",
        "max_nav_error", "max_cash_error", "max_basis_error", "max_average_error",
        "max_return_error_bp", "broker_twr", "computed_twr") if k in result}, indent=2))
    if args.apply:
        review = call("flex/review?as_of=" + result["to"])
        if any(result.get(k) != v for k, v in review["summary"].items()):
            raise SystemExit("Stored review differs from import response")


if __name__ == "__main__":
    sys.exit(main())
