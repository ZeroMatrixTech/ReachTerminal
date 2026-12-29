# ReachTerminal

默认使用 **C++ / GTK 原生桌面前端**，不需要浏览器或 WebView。运行 `./scripts/desktop.sh`。参见 [原生桌面说明](docs/native-desktop.md)。IBKR 官方网关登录与双重验证仍使用其官方外部登录流程。

An open-source, self-hosted investment research terminal. Native GTK frontend, C++20
backend and PostgreSQL database. The optional local web UI shares the same API. No broker order submission code.

## 从结单到风险分析

原生终端现有 16 个工作区。已有逐日 Flex 历史可直接使用，首次导入请先在「数据中心」[预览并核对结单](docs/native-desktop.md#ibkr-逐日流水)。

| 想了解的问题 | 工作区 |
| --- | --- |
| 资金赚了多少，哪些交易和费用影响最大？ | [长期收益](docs/native-desktop.md#长期收益)与[收益归因](docs/native-desktop.md#收益归因)展示净值、持仓成本、TWR、XIRR 和逐股贡献。 |
| 与基准相比，收益和风险来自哪里？ | [基准与风险](docs/native-desktop.md#基准与风险)比较同区间回报、回撤和风险调整指标。[策略绩效](docs/native-desktop.md#策略绩效)可按七种维度拆分，查看相关性与风险贡献。 |
| 市场、配置、选股和汇率各有什么影响？ | [因子与压力](docs/native-desktop.md#因子与压力)提供六因子分析、Brinson 归因及价格与汇率冲击。 |
| 哪些仓位占用风险预算，压力下还有多少缓冲？ | [风险预算](docs/native-desktop.md#风险预算)对照历史和期末仓位代理，展示 VaR、ES、滚动暴露及假设期权与保证金联合重估。 |
| 当时能看到哪些财务披露？ | [三大财报](docs/native-desktop.md#三大财报)按披露日期回看年度、单季和时点数据，可追溯至原始申报。 |

[查看本版范围、合成界面示例与验收结果](docs/release-0.1.0.md)。软件不收取订阅费，第三方数据的费用、覆盖和使用权限由对应来源决定。

## IBKR read-only data queries

Client Portal Gateway connection settings, symbol/company search, contract details,
market snapshots and historical daily previews are available in Data Center.
Run `./scripts/gateway.sh --check` to validate device and Java prerequisites.
Start `./scripts/gateway.sh`, then use Data Center in `./scripts/desktop.sh` to sign in.
See [IBKR setup, scope and verification](docs/ibkr.md). No generic API key is required.

## Real public data

Use `./scripts/desktop.sh` for the user workspace. The optional web UI is served
by `./scripts/live.sh` on **http://127.0.0.1:8788**.
SEC financials and US/USD raw daily OHLCV are connected. IBM works with the official
public trial; other symbols need a personal free provider key. See [setup and measured coverage](docs/live-data.md).

## What works in 0.1.0

- Sixteen native workspaces cover portfolio, long-term performance, performance attribution, benchmark risk, strategy analysis, factors and stress, risk budgets, company research,
  financial statements, valuation, risk and strategies, news and research notes,
  imports, hypothetical hedges, broker margin reports and macro data.
- Cash-equity ledger with strategy-scoped FIFO, fractional shares, commissions,
  deposits/withdrawals, dividends, interest/tax/fees, paired FX transfers, splits,
  historical USD cost basis, price/FX attribution, and broker snapshot reconciliation.
- Immutable, atomic, idempotent JSON imports and audited PostgreSQL persistence.
- IBKR Activity Flex XML history for cash equities and settled FX fees, daily NAV and
  TWR checks, with broker lot costs alongside strategy FIFO. No Flex token required.
- [Investor returns and attribution](docs/data-contract.md#flex-investor-returns-and-attribution)
  for daily Flex accounts, with explicit commissions, fee refunds, monthly and
  execution-size breakdowns. The read-only CLI is `reachterminal analyze-flex [YYYY-MM-DD]`.
- [Risk and benchmark comparison](docs/data-contract.md#flex-benchmark-and-risk-statistics)
  using verified Flex returns. Refresh public data with `reachterminal refresh-benchmarks`
  and read the private analysis with `reachterminal risk-flex [YYYY-MM-DD]`.
- [Strategy performance](docs/data-contract.md#flex-strategy-performance) with local instrument and purchase labels, FIFO holding periods, additive return and risk contributions, rolling ratios and pairwise correlations. Run `reachterminal strategy-flex [YYYY-MM-DD]` for private analysis.
- [Factor exposure, Brinson attribution and stress](docs/data-contract.md#flex-return-drivers)
  on daily Flex accounts. Compare an explicit sector policy with the global index,
  inspect single-day influence and reprice the closing positions. See the
  [native setup](docs/native-desktop.md#因子与压力) and `reachterminal drivers-flex [DATE [PERIOD [EQUITY_PERCENT]]]`.
- [Risk budgets](docs/native-desktop.md#风险预算) for realized Flex returns and a
  fixed-weight closing portfolio proxy. Inspect VaR, Expected Shortfall, rolling
  factor exposures and a joint option and margin stress. The read-only CLI is
  `reachterminal budget-flex [DATE [-]]`. See [model limits](docs/data-contract.md#flex-risk-budgets).
- SEC CompanyFacts JSON import and optional fixed-endpoint HTTPS fetch; registered CIK
  binding, source documents, annual, discrete-quarter and instant views, filing cutoffs,
  restatement history. Global markets supported through normalized manual imports.
- Annual P/E, P/B, net margin and OCF-minus-capex yield with missingness and period guards.
- User-assumption FCFF DCF, sensitivity table, persisted model versions, equity/FX stress.
- Research notes, imported news links and consensus records with explicit provenance.
- Entirely synthetic global demo. No real account data, vendor data bundle or cloud service.

## Quick start (Linux)

Requires a C++20 compiler, CMake >=3.20, PostgreSQL >=14, cpp-httplib >=0.18,
nlohmann/json >=3.11, libcurl, OpenSSL and libxml2. Debian/Ubuntu packages:

```sh
sudo apt-get install build-essential cmake ninja-build pkg-config postgresql libpq-dev \
  libcpp-httplib-dev nlohmann-json3-dev libcurl4-openssl-dev libssl-dev libxml2-dev libgtk-3-dev python3
./scripts/desktop.sh
```

Run as a regular user. The desktop launcher builds missing executables, starts a
local user service on port 8788 if necessary and opens the GTK window. It uses
`reachterminal_live` in a private Unix-socket cluster under `.local/`. Run
`./scripts/dev.sh --build-only` for compilation and CTest without starting a database.
For the optional browser demo, use `./scripts/dev.sh` and **http://127.0.0.1:8787**.
Demo data can only be loaded into an empty demo or test database.

On the development machine used for the initial implementation, dependency packages
are unpacked under `.local/deps/`; the launcher recognizes these without sudo.
That ignored directory is local setup, not part of the source distribution.

To use your own PostgreSQL instance:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build --output-on-failure
export REACH_ENV=user REACH_PORT=8788 REACH_DESKTOP_PORT=8788
export REACH_DATABASE_URL='host=127.0.0.1 dbname=reachterminal_live user=reach'
./build/reachterminal serve
```

Run `./build/reachterminal-desktop` from another terminal on the same machine.
Create the database and role before starting the service. The app applies `db/001_initial.sql`.
Stop the development database with `./scripts/stop-db.sh` after stopping the server.

## Runtime settings and shutdown

| Variable | Use |
|---|---|
| `REACH_DATABASE_URL` | PostgreSQL connection for server and CLI; setting it skips the launcher's private database setup |
| `REACH_PG_BIN` | PostgreSQL binary directory for local development setup |
| `REACH_PG_PORT` | Private development database port (default `55433`) |
| `REACH_BUILD_JOBS` | Development build parallelism (default `2`) |
| `REACH_PORT` | Local API port (desktop `8788`, demo `8787`) |
| `REACH_ROOT` | Device state and demo root. Launchers set the checkout or package workspace |
| `REACH_SEC_USER_AGENT` | Contact user agent for optional SEC fetches |

Run `./scripts/dev.sh` as a regular user. Stop the foreground server with Ctrl+C,
then run `./scripts/stop-db.sh` for the launcher's private database. This script
does not stop an external PostgreSQL instance. Stopping preserves `.local/pgdata`;
restart with the corresponding launcher. The server embeds the web UI and SQL.
Only the optional demo loader needs `examples/demo.json` in the workspace.

## Import your data

For daily Flex statements, start the private user service, then select every file
from inception together in the native Data Center. The local CLI defaults to preview.
Keep the originals outside the checkout. See the [Flex contract](docs/data-contract.md#daily-activity-flex-history).

```sh
python3 scripts/import-flex-history.py /private/path/*.xml
python3 scripts/import-flex-history.py --apply /private/path/*.xml
```

For normalized data, SEC documents or a legacy STK-only file, use the connected CLI.

```sh
./build/reachterminal import examples/instrument.json
./build/reachterminal import-sec /path/to/companyfacts.json us:aapl
./build/reachterminal import-flex /path/to/flex.xml
./build/reachterminal import /path/to/normalized.json
./build/reachterminal export > /private/location/workspace.json
```

The CLI uses `REACH_DATABASE_URL` from its own shell. The development launcher sets
its connection only inside the launched process; another terminal must set it explicitly.
From the repository root, with the development database running:

```sh
export REACH_ENV=demo
export REACH_DATABASE_URL="host='$PWD/.local/socket' port=55433 dbname=reachterminal"
./build/reachterminal export > /private/location/workspace.json
```

Replace the output path with an existing private directory. If you changed
`REACH_PG_PORT`, use that port here too. Never commit account exports.
For live SEC fetching, set a real project/contact user agent before starting:

```sh
export REACH_SEC_USER_AGENT='ReachTerminal your-contact@example.org'
```

Register the instrument's `sec_cik` first. Fetches are user-triggered, single-request,
rate-limited and TLS-verified; no scraping proxy or shared API key is required.
See [data contract](docs/data-contract.md) and [architecture](docs/architecture.md).

## Important boundaries

The data coverage depends on the configured providers and your account entitlements.

- No TWS account stream, continuous real-time quote stream, broker margin engine,
  derivatives ledger, automatic global filings parser, full-text
  news feed or bundled global analyst-consensus history in this release.
- SEC mapping covers an explicit US-GAAP/DEI subset, not custom tags, segments or IFRS
  automation. Missing inputs stay missing. Free access is not a promise of redistribution rights.
- The ledger supports long cash equities. The separate scenario tool models
  options and futures, including theoretical Greeks. Unsupported Flex asset classes/corporate
  actions abort the import; normalize supported splits explicitly. No partial silent skips.
- Ledger starts at zero. Import complete history or explicit documented opening cash
  and acquisition lots. Imported broker balances are **checks**, never inferred deposits.
- Strategy-scoped FIFO is an analytical attribution policy and can differ from broker
  tax-lot accounting. Trade date accounting is used, not settlement-date cash accounting.
- USD is the initial base currency; dated FX is USD per local unit, carried forward
  at most seven calendar days. Price marks are daily and flagged stale after four days.
- Workspace USD performance uses linked closes with an end-of-day external flow assumption.
  The separate Flex panel uses the exported daily TWR and verifies it against closing
  equity including dividend accruals and a beginning-of-day cash flow assumption.
  Missing valuations or a nonpositive denominator interrupt the index. Rolling
  1/3/5/10-year, YTD and calendar intervals use their own starting close. Annualization
  uses ACT/365 after a full year. Drawdowns depend on the observations available.
- Stress results are model estimates, not IBKR margin requirements or liquidation thresholds.
- Bind is localhost only; Host/Origin checks, per-session write token and CSP protect
  the local app. Not designed for unauthenticated Internet hosting.

## Tests and contributions

```sh
ctest --test-dir build --output-on-failure
python3 tests/runtime_guard_test.py
python3 tests/isolated_http_test.py
python3 tests/check_ibkr_test.py
node tests/gateway_session_test.mjs
python3 scripts/test-isolated.py
```

The isolated runner creates a fresh private PostgreSQL cluster, mock HTTPS Gateway and
configuration directory. Mutating tests refuse user/demo instances before any write.
Test runtimes cannot connect to real Gateway ports or external SEC/Alpha services. See the [repository review](docs/review-2026-12.md) and [earlier verification](docs/verification.md).
Financial changes need independently computed expected values and regression cases.
Contributions for additional markets should include source terms, reproducible fixtures,
unit/period mapping and missing-data behavior. Keep provider adapters separate from accounting.

MIT applies to ReachTerminal code. Dependencies and external data retain their own licenses.
See [third-party notices](docs/third-party.md) and [roadmap](docs/roadmap.md).

## v0.1.0 扩展

新增衍生品假设对冲、IBKR 券商保证金监控、世界银行年度宏观和美联储官方新闻工作区。详见 [发布范围与验收](docs/release-0.1.0.md)。这些工作区保留数据来源和未知状态；欧式期权模型、券商保证金和现金股票账本各自计算。

## 本地内嵌发行版

前端和迁移 SQL 已内嵌到 C++ 可执行程序；不依赖运行目录里的前端资源。二进制打包与网关登录反馈见 [本地内嵌说明](docs/embedded-local.md)。
