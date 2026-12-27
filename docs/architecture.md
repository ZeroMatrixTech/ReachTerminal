# Architecture

## Runtime

The GTK desktop runs two local HTTP workers for the ledger and IBKR. Each worker
owns its client session and sends its expected workspace on each request. The
optional browser interface loads embedded assets from the same C++ server.
C++ owns validation, accounting, selection, valuation and persistence.
libpq connects to PostgreSQL. libxml2 handles Flex, libcurl handles fixed-host SEC HTTPS,
and SHA-256 identifies immutable source documents. No order API exists.

## Persistence and consistency

Separate entity tables store a primary ID, immutable JSONB payload and insertion timestamp.
PostgreSQL views expose typed trade and financial-history fields for SQL research.
JSONB is deliberate in v1 to retain provider metadata and allow independent adapters;
it is not a general-purpose unvalidated document store. All writes pass C++ validators.
Use the API/CLI rather than direct SQL writes. Future typed migrations can preserve IDs.

Imports run under a transaction and advisory lock, merge with current state, validate
references and replay the complete ledger before writing. Conflicting immutable IDs
fail the whole batch. Repeat records are counted, not duplicated. Import audits commit
with their records. Raw SEC documents remain in PostgreSQL. New Flex file imports
store normalized private data and a receipt. Keep the original XML in private storage.
Database requests use one serialized libpq connection. Only requested collections
are loaded for portfolio, instruments, research, peers, macro and hedge queries.
Multi-table reads outside a transaction run at repeatable read. IBKR endpoints
use a separate mutex for the gateway client and avoid the database. Network calls
for SEC, daily bars and public sources still share the database queue.

## Financial calculation

Ledger quantities and amounts use signed 64-bit fixed point (six decimals) and 128-bit
intermediate multiplication. Amount limit is 9 trillion currency units; overflow fails.
Proportional basis allocations round half away from zero, with the last sale taking the
remaining lot cost exactly. Valuations, historical-FX conversions and DCF use floating
point, are estimates, and retain inputs. They are not statutory/tax accounting output.

Trades sort by date, optional numeric `sequence`, then immutable ID. Splits occur before
trades on their effective date and adjust every matching account/instrument strategy lot.
Each strategy independently matches its own FIFO lots. Buy commissions enter basis;
sell commissions reduce proceeds. Cash dividends/interest/fees/taxes are separate events.

NAV is marked securities plus cash at as-of FX. Economic P&L is NAV less signed external
flows converted at flow-date FX. Security unrealized P&L is current value less historical
base basis. Price component is local gain at current FX; FX component is local basis
times the change in FX. Cash FX revaluation and conversion differences are not assigned
to stock strategies; hence strategy P&L is not a complete account attribution waterfall.

Missing historical FX or marks suppress affected totals, not silently substitute zero.
Closed positions retain missing-history flags because their realized P&L is unknown.
Quote/FX dates cannot exceed the analysis/event date. FX forward-fill has a seven-day cap.
Multiple conflicting marks for the same instrument/date or FX currency/date are rejected.
After a split, raw quotes predating the event cannot value the new share count.
The curve includes relevant FX dates and the requested as-of date. A missing
valuation or nonpositive previous NAV breaks the index. FIFO events, signed
cash flows and marks advance chronologically once per request. Current holdings
and cash are valued at each observation. The point-in-time path uses the same
event handlers. Each historical range links independently from its own close.

## Fundamental research

Facts retain period start/end, period kind, unit, filed date, source, accession and tag.
An as-of query first filters disclosure dates, then selects latest annual/instant periods
within each concept/unit/kind; latest disclosure wins within period, mapping priority
breaks same-date collisions. All versions remain visible. No quarterly annualization,
synthetic TTM, Q4 derivation or segment aggregation is performed in v1.
SEC input CIK must match the instrument registration. SEC facts have a constrained
US-GAAP/DEI mapping. Other markets use normalized reviewed data. The statement
grid matches annual and discrete quarterly durations by both endpoints, joins
balances by exact end date and exposes separate instant-only dates. The local
SEC archive can be replayed by registered CIK. Replaying only adds missing facts.

## Security and operations

Loopback bind, strict Host/Origin checking and a session token on mutations are default.
No CORS allowance. CSP disallows third-party scripts/frames. UI text is escaped; external
links permit http(s) only. Import payloads are capped at 32 MiB. XML DTD/entity inputs
are prohibited. SEC URLs are assembled from numeric CIKs; no arbitrary fetch URL or
redirect is accepted. TLS verification remains enabled.

Local OS access is the trust boundary. Workspace export includes private account data;
keep it out of Git. Do not expose the service via a tunnel or shared server without
adding authentication, authorization, encrypted transport and a multi-user data model.

## API

GET: `/api/session`, `/api/health`, `/api/instruments`, `/api/portfolio?as_of=YYYY-MM-DD`,
`/api/research?instrument=ID&as_of=DATE`, `/api/peers`, `/api/news`, `/api/data`, `/api/export`.

POST: `/api/import`, `/api/import/flex`, `/api/import/sec?instrument=ID`, `/api/sec/fetch`, `/api/sec/reindex`,
`/api/dcf`, `/api/stress`, `/api/notes`, `/api/valuations`, `/api/demo` (empty DB only).
Mutations require the `X-Reach-Token` from `/api/session`. There are no broker trade routes.

API revision 4 adds `POST /api/flex/history` with `documents` (an array of XML
strings) and an optional boolean `apply` that defaults to false. The endpoint requires
the current session token and an explicit `X-Reach-Environment` header. The daily
importer validates the supplied history separately, then rechecks ledger conflicts
under the database lock for a write. `GET /api/flex/review?as_of=DATE` returns the
most recent completed import review ending on or before that date. Its scope is the
single exported account and period. Later unrelated ledger changes do not revise
this historical receipt.

API revision 5 adds `GET /api/flex/performance?as_of=DATE` with the explicit
`X-Reach-Environment` header and `reachterminal analyze-flex [YYYY-MM-DD]` for an
existing database. The CLI runs before schema migration. Both paths use a single
repeatable-read, read-only snapshot of the account's daily receipt and its
normalized Flex events. An empty object indicates no applicable statement.
The response contains the actual closing date, periods and daily components.
No raw XML, gateway session or new data import is needed. The output is private
financial data even though the response omits the account ID.

API revision 6 adds `GET /api/flex/risk?as_of=DATE&benchmark=NASDAQNQGIT&rate=DGS3MO&flow_pct=20`
and `reachterminal risk-flex [DATE [NASDAQNQGIT|SP500 [DGS3MO|ZERO [FLOW_PERCENT]]]]`.
These share the read-only Flex path and never fetch market data. The flow
threshold is an integer from 1 to 100. An empty object indicates no applicable
account history. Each period contains the full daily portfolio statistics,
a separately aligned comparison and sensitivity tables for large cash flows
and commissions. Dates are capped at the last statement on or before the
requested date. A missing reference cannot replace actual portfolio returns.

`POST /api/benchmarks/refresh` takes an empty JSON object and the session token.
Both routes require `X-Reach-Environment`. The equivalent CLI command is
`reachterminal refresh-benchmarks`. Only the user environment can refresh.
Three fixed FRED requests contain only series IDs. They use a separate server
lock, no broker session and no ledger writes. Each validated download is
atomically replaced under `~/.local/share/ReachTerminal/benchmarks/` with
a source and retrieval-date header. Per-series failures keep the previous
file. A refresh response gives status by series. Check the end dates after a
partial refresh. Test mode reads only tagged synthetic files in the disposable
workspace. No reference cache enters account exports or application packages.
See [risk statistics](data-contract.md#flex-benchmark-and-risk-statistics).

## Scaling boundary

The former 2,000-date cutoff is gone. Requests still read projections into memory,
revalue positions on each available date and transfer the full curve. The GTK client
limits a response to 32 MiB. Before larger deployment, add indexed typed projections, daily
materialized accounting snapshots and background provider jobs, verified against this engine.

## Strategy workstation

API revision 7 adds `GET /api/flex/strategy` with optional `as_of`,
`dimension` (strategy, sector, industry, country, currency, holding or instrument),
`window` (20, 60, 120 or 252), `period` (ALL or an available risk-period label),
`benchmark` and `rate`. Defaults are strategy, 60, ALL, NASDAQNQGIT and DGS3MO.
The read-only CLI is
`reachterminal strategy-flex [DATE [DIMENSION [WINDOW [PERIOD [BENCHMARK [RATE]]]]]]`.
It runs before migrations on the same repeatable-read snapshot as investment
analysis. An empty object indicates no applicable statement. The view returns
the available periods, grouped metrics, matrices, rolling endpoints, eligible
purchase and contract keys, the label revision and the FIFO sale breakdown.

`POST /api/flex/strategy/label` accepts exactly `as_of`, `revision`, `key`
and `label`. Use a returned contract or purchase key and the revision from
the same GET. An empty label removes that override. Labels are limited to
96 UTF-8 bytes and exclude control characters and reserved display values.
Both routes require the explicit workspace header. POST also needs the
session token. Demo mode is disabled.

The private profile directory is `~/.local/share/ReachTerminal/strategy`
for users and `REACH_ROOT/synthetic-strategy` for tests. The file namespace
is derived from mode and validated owner. The identifier is a scope key,
not encryption. Files declare scope, environment, version and purpose.
The directory is private, writes lock the directory and replace a mode-0600
file atomically. Label changes are separate from metadata, immutable events,
database exports and gateway state. The metadata join verifies the first
trade of each contract and the date, currency and amount of linked postings.
Rebuild the index when extending the statement set. Tests use synthetic inputs
in a separate cluster and directory. No schema migration is required.

### Flex return drivers

API revision 8 adds `POST /api/flex/drivers`. This calculation uses the same
snapshot as `investment_analysis`. It accepts a session token, the matching
`X-Reach-Environment` header and a JSON object up to 32768 bytes. No query
parameters are supported. It only reads data. Neither the hypothetical shocks
nor the policy weights are saved. An empty object means no applicable history.

```json
{
  "as_of": "2025-12-31",
  "period": "ALL",
  "equity_pct": 60,
  "scenario": {
    "equity": -0.15,
    "fx": -0.05,
    "sectors": {"Health Care": -0.20},
    "currencies": {"CAD": -0.08},
    "instruments": {"ibkr:7": -0.25}
  }
}
```

Only `as_of` is required. Use one of the returned `periods` (default ALL).
The policy weight is an integer 0 to 100, default 100. Scenario numbers are
fractions. For the available keys, read `stress.sectors`, `stress.currencies`
and `stress.instruments` for the chosen period. The targets in the example
are illustrative and must be replaced with current keys. The service rejects
unknown fields, unknown targets, USD overrides and more than 128 overrides
per map. Each override replaces a broader assumption. Use price shocks from
−1 through 1 and FX shocks greater than −1 through 1.

The CLI is `reachterminal drivers-flex [DATE [PERIOD [EQUITY_PERCENT]]]`.
It runs before migrations, returns the standard scenarios, and never fetches
data. The result includes sensitive daily bases, holdings and cash. Keep it
private. `brinson.issue` and `factors.issue` report reference problems
independently. Model-specific issues appear in each fit. `brinson.curve`
contains daily, unlinked effects and weights for independent aggregation.
See [calculation details](data-contract.md#flex-return-drivers).

The optional execution close map in the account metadata is keyed by trade ID
and checked against the instrument, execution date, currency, quantity and
price. Position marks take precedence and conflicting closes are errors.
The public series are versioned separately in `prices.json` and `factors.json`.
User paths are under `~/.local/share/ReachTerminal/drivers/`. Test processes
only use `REACH_ROOT/synthetic-drivers/`. Each cache declares its mode, kind
and vintage. The local reader rejects symlinks, oversized files, wrong
series sets and future observations. A historical view cuts off observations
at its last report date. No database or gateway migration is needed.

## Risk budget API

Revision 9 adds `POST /api/flex/budget` for the user and isolated test
environments. It requires the session token, matching `X-Reach-Environment`,
no query string and at most 65536 bytes of JSON. Only `as_of` is required.
The CLI `reachterminal budget-flex [DATE [-]]` runs before migrations. Pass
`-` after the date to supply the same options on standard input, omitting
`as_of`. Both paths calculate on demand from the local data, without writes
to the ledger, labels or gateway. Treat the response as private.

```json
{
  "as_of": "2025-12-31",
  "period": "ALL",
  "dimension": "sector",
  "basis": "history",
  "window": 60,
  "confidence_bp": 9500,
  "targets": {},
  "limits": {},
  "joint": {}
}
```

- Pick a returned period. Dimensions are `sector`, `industry`, `country`,
  `currency`, `holding`, `instrument` and `strategy`. They affect history only.
  Both `history` and `snapshot` are returned. The latter is grouped by position.
  Use a window of 30, 60, 120 or 252 and a confidence of 9500, 9750 or 9900
  basis points. The empty result means no daily Flex data through that date.
- `targets` maps every current `groups[].key` of the selected basis to a
  nonnegative fraction, totaling one. Empty means equal shares. Omit
  unconfigured `limits` keys. Each of `volatility`, `var` and `es` is a
  positive fraction (0.02 means 2%). Negative remaining capacity signals a
  breach. Missing measurements produce null status. The other basis keeps
  equal shares. The walk-forward backtest belongs to history only.
- `joint.options` accepts up to 64 objects. Copy an `id` from the returned
  `joint.underlyings` into `underlying`. Supply `right` (put or call),
  `strike`, nonzero signed integer `contracts`, positive integer `multiplier`
  and `days`, and annual fractions `volatility`, `rate` and `yield`.
  Spot is the actual closing mark. Unknown fields and other positions fail.
- All `joint.shock` fields are optional. Defaults are `equity` −0.20,
  `fx` −0.10, `vol_shift` +0.10, `rate_shift` 0, integer `days` 0 and
  `margin_change` +0.25. The first two are relative price changes.
  Volatility and rates shift additively. Days cannot exceed the first expiry.
- When present, `joint.margin` requires the USD amounts `equity_loan`,
  `initial`, `maintenance`, `option_initial`, `option_maintenance` and a
  `collateral_fraction` between zero and one. Explicit positive option
  requirements are mandatory for shorts when estimating margin. No add-on
  is permitted without a modeled option. Omit the object to leave all margin
  results unknown. See [calculation details](data-contract.md#flex-risk-budgets).

The private strategy index now supports historical USD conversion rates
for currencies in the account's currency cash reports. Inconsistencies
with the same account's Flex ledger rates stop the calculation. The test
mode uses only its own synthetic cache. Neither endpoint downloads data.
