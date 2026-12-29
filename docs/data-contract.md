# Data contract v1

Imports are a JSON object whose keys are any subset of the collections below. Arrays
contain records with an immutable `id` (ASCII letters/digits and `_.:@/+-`, max 180).
Unknown collections fail. Same ID/same payload is idempotent; same ID/different payload
fails the entire batch. Correct a mistake by reconstructing a clean database from reviewed
exports; deletion/supersession workflows are not implemented yet. Never edit production
database rows to bypass validation.

Dates are ISO `YYYY-MM-DD`. Accounting decimals are **strings**, no exponent notation,
max six fractional digits, absolute value <=9,000,000,000,000. No implicit missing=zero.
All sourced records require `source` and `source_url`; URLs may be `https://`, `http://`,
`manual:` or `demo:`. The UI only creates clickable external links for http(s).

## Collections

| Collection | Required fields in addition to id |
| --- | --- |
| instruments | symbol, name, exchange, country, sector, currency (ISO 3 letters), asset_class=`STK`; optional sec_cik (numeric string) |
| trades | account, instrument, strategy, date, quantity (signed), price (>0), fee (>=0), currency, source, source_url; optional sequence (nonnegative integer) |
| cashflows | account, strategy, date, currency, amount (signed), kind, source, source_url |
| quotes | instrument, date, currency, price (>0), status, source, source_url |
| fx | currency, base=`USD`, date, rate (>0), source, source_url |
| splits | account, instrument, date, ratio (>0 new shares/old shares), source, source_url |
| facts | instrument, concept, value, unit, period_start, period_end, period_kind, filed, accession, taxonomy, tag, source, source_url; optional priority (integer, smaller preferred) |
| bars | instrument, date, currency, open, high, low, close, volume, source, source_url |
| reconciliations | account, date, currency, source, source_url; cash and/or instrument + quantity |
| estimates | instrument, concept, period_end, published, unit, value, analyst_count (>0 integer), statistic=`mean` or `median`, source, source_url |
| news | title, date, source, source_url; optional instrument, summary |
| notes | instrument, title, body, date |
| valuations | instrument, title, date, assumptions and exactly matching result from `/api/dcf` |
| raw_sources | date, source, source_url, document (JSON object or XML string) |

### Ledger rules

`quantity > 0` buys, `< 0` sells. Fee is always positive, charged in instrument currency.
Strategy is explicit; FIFO matches only within `(account,instrument,strategy)`. A sale
cannot consume another strategy's lots, and shorts are rejected even if aggregate account
quantity remains positive. Trade sequence matters for same-day trading; if absent, ID
lexicographic order breaks ties. Populate sequence with a consistent chronological ordering.
Strategy assignments are immutable in v1; plan tags before importing. Flex uses orderReference
when populated, otherwise `unallocated`.

Cashflow kinds: `deposit` (>0), `withdrawal` (<0), `dividend`, `interest`, `fee` (<=0),
`fee_refund` (>0), `tax` (<=0), `fx_transfer`. Negative dividend/interest values permit reversals/debits.
`fx_transfer` requires `transfer_id` shared by exactly two opposite-signed currency legs,
same account/date. Actual executed exchange rate may differ from valuation FX; differences
remain in account economic P&L. Broker commissions must not also be imported as cash fees.

Opening ledger is zero; full history or reviewed opening cash/acquisition lots is required.
Opening cost basis and initial capital must be explicitly modeled, not inferred from a broker
snapshot. Partial imports may show negative cash or reconciliation residuals.

FX is **USD per one local unit** (EUR 1.10 means EUR 1 = USD 1.10). It is selected at/before
each transaction and valuation date, with at most seven calendar days of forward fill.
No implicit unit rate except USD. Conflicting same-currency/date FX and same-instrument/date
quotes fail rather than choosing arbitrary provider IDs. Daily price marks can be stale;
staleness is shown. Calendar/session-specific freshness policies are future work.

Splits multiply every remaining lot quantity in the account/instrument, preserving total
cost. Fractional amounts below a microshare fail. Cash-in-lieu, mergers, spinoffs, cost-basis
transfers, return of capital and rights issues require future adapters; do not fabricate trades.

Pre-split marks are suppressed on and after a split until a new mark arrives.
Incomplete market values propagate to affected strategy, currency and sector totals.
Reconciliation uses the exact as-of date. A single import row can carry both
`cash_difference` and `quantity_difference` in the output, each equal to ledger
balance less the reported snapshot. Preserve six decimal places when comparing.

### Historical performance

`GET /api/portfolio?as_of=YYYY-MM-DD` returns the closing USD observations in
`curve`. Each includes `date`, `nav`, `pnl` (NAV less cumulative dated net
deposits), `stale`, `factor`, `return_index` and `drawdown`. An unobservable value
is null. The calendar takes ledger events, relevant price and FX marks and the
requested cutoff. No trading-day or holiday calendar is inferred.

The index starts at 100 at the opening observation's close. Leading nonpositive
closes are skipped. The step from close A to B uses
`(NAV_B - (external_B - external_A)) / NAV_A`. External denotes cumulative signed
deposits and withdrawals valued at flow-date FX. Same-day flows are treated as
end-of-day. A missing valuation, a nonpositive denominator or a negative step
breaks the series. A later independent range can still have a valid base.

`performance.ranges` contains ALL, and YTD, 1Y, 3Y, 5Y and 10Y where the closest
earlier close is at most seven calendar days before the target (including the
target itself). `performance.years` contains observed calendar years with a
`partial` flag. Annual returns use the prior year-end close when available.
Each range identifies `start`, `end`, `observations`, `net_flow`, `profit`,
`cumulative`, `annualized`, `max_drawdown`, `peak`, `trough`, `stale_days`,
`break_date` and `issue`. Rates are fractions. Annualization requires a calendar
anniversary and raises the linked factor to 365 divided by elapsed days.
The drawdown is the lowest index-to-running-peak ratio minus one. Unobserved
intraday moves are outside this calculation. A stale day counts an observation
with at least one held quote older than four days.

### Financial facts

The statement view has 31 canonical rows. Labels and order live in `backend/statements.hpp`.

| Sheet | Concepts |
|---|---|
| Income | revenue, cost_of_revenue, gross_profit, research_development, selling_general_admin, operating_income, income_tax, net_income, eps_diluted |
| Balance | cash, receivables, inventory, current_assets, ppe_net, goodwill, assets, payables, debt_current, current_liabilities, debt_noncurrent, liabilities, retained_earnings, equity, shares |
| Cash flow | operating_cashflow, share_based_compensation, capex, investing_cashflow, dividends_paid, share_repurchases, financing_cashflow |

Custom concepts are retained in history without assuming equivalence.

`period_kind`: annual (330–400 day duration), quarter (60–120 days), instant (no start),
other (retained but not fed into annual metrics). `filed` must be >= period_end.
Units are explicit, e.g. USD, EUR, shares, USD/shares. No USD/EUR or EPS/income co-aggregation.
Monetary facts are in currency units, not millions, unless an adapter converts and preserves
that provenance. Capex canonical convention is positive outflow. Report period selection
is latest end date, latest available disclosure, then tag priority; all versions are retained.

SEC imports require an instrument registered with matching `sec_cik`. The adapter maps an
explicit standard US-GAAP/DEI subset; tags and accession are preserved, unsupported custom
or IFRS tags are not automatically equated. Other markets must be reviewed into this schema.
Discrete quarters are shown independently. Six- and nine-month durations remain
in history. No synthetic TTM or inferred Q4 is displayed.

`GET /api/research` includes `statements.annual`, `statements.quarter` and
`statements.instant`. Each has `periods` ordered newest first and `sheets` keyed
by `income`, `balance` and `cashflow`. The instant view has only `balance`.
Durations require identical start and end dates. Balances use the exact end
date. A row has `concept`, `label`, `unit` and a parallel `cells` array. Each cell
is null or holds the original decimal, ID, filing date, form, accession, source,
URL and tag. Only listing currency, shares and matching EPS units enter the grid.

`POST /api/sec/reindex` accepts `{"instrument":"us:ibm","apply":false}` with
the current workspace token. The default preview returns `documents`, `available`,
`inserted` and `applied`. Explicit `apply:true` imports only absent facts from the
issuer's locally stored CompanyFacts documents in one transaction. It performs
no network fetch, keeps the source documents and rejects CIK mismatches.

`GET /api/research` returns `annual_series` by concept and unit. Each series has a
`values` array ordered by end and start dates. Each point includes the original
value, filing date, ID and accession. The latest disclosure available at the as-of
date wins for a given reporting interval. `history` retains earlier versions.
EPS must use the listing currency per share and share counts must use `shares`.
EPS and share counts from a pre-split period are withheld from price ratios.

Consensus is separately stored under estimates. Do not label an individual forecast as a
multi-analyst consensus. Published date controls as-of visibility. Source redistribution
rights are the importer's responsibility; the project bundles no consensus dataset.

### DCF

Assumptions: numeric fcff, growth, wacc, terminal_growth, net_debt, shares, integer years
(1–20), currency, sector. Rates are fractions (`0.10`, not `10`). FCFF and debt use the same
currency units, shares is count. Positive FCFF/shares required, WACC > terminal growth.
Sector `Financials` is excluded. All assumptions are user inputs; annual OCF-capex is not
silently substituted for unlevered FCFF. Sensitivity calculations vary WACC/terminal growth.

`POST /api/dcf/sensitivity` accepts the same payload as `/api/dcf`. The response
includes the unchanged `base`, three terminal growth rates (`growth`) spaced by
0.005 and three `rows` spaced by 0.01 in `wacc`. Each row contains three `per_share`
values. Out-of-range neighbours are null. Invalid base assumptions reject the request.
Saved valuations must use the instrument currency and an eligible sector.

## Daily Activity Flex history

The GTK Data Center and `scripts/import-flex-history.py` submit 1–32 complete daily
files together. Use the [IBKR Activity Flex editor](https://www.ibkrguides.com/clientportal/performanceandstatements/flex.htm)
with XML format, daily statements, exchange rates, YYYYMMDD, HHmmss and semicolon
separator. Include all fields in these nine sections.

| Section | Required detail |
|---|---|
| Trades | EXECUTION, STK or CASH, numeric tradeID, ExchTrade, signed quantity, proceeds, commissions and currency, cost, realized P&L, notes, multiplier 1, zero execution taxes |
| CashTransactions | Detail with transactionID and reportDate. The posting date determines the balance day |
| OpenPositions | SUMMARY including position, markPrice, positionValue, costBasisMoney and costBasisPrice |
| CashReport | Native Currency rows including startingCash, endingCash and commissions |
| EquitySummaryInBase | Closing USD row for the statement date including total, cash, stock and dividendAccruals |
| ChangeInNAV | USD startingValue, endingValue, depositsWithdrawals and twr as a percentage |
| ConversionRates | Positive USD per local unit for relevant currencies, representable to six decimals |
| CorporateActions and Transfers | Both sections present and empty. Events require separate review |

This adapter expects one USD account with zero opening balances and no missing weekdays.
The user service accepts IDs containing 1–3 capital letters and 4–16 digits, excluding
the DU paper prefix. Test imports accept only the fixture identities A and TEST_*.
The daily route is disabled in demo mode. Original XML is never needed by the tests.
There is a 32 MiB limit on the combined encoded request. Submit the full file set
again to extend history. Corrected or conflicting records need separate review.

STK trade prices and shares must fit the fixed-point ledger. Cash transaction amounts,
FX legs and commissions round to six places. FX execution quantity and proceeds
are the two internal legs. FX fees use the cash report's native commission amount
after stock fees are removed. A second check compares the USD total with CASH execution
commissions. Closing cash is never used to invent a transaction. Trades on the
same day are ordered by timestamp and numeric tradeID.

The same FIFO replay used for portfolio analysis checks daily positions and balances.
The broker basis check sums signed Trade.cost and compares the result and per-share
cost with [open positions](https://www.ibkrguides.com/reportingreference/reportguide/open%20positionsfq.htm).
The [SL code](https://www.ibkrguides.com/reportingreference/reportguide/codes_default.htm)
denotes specific-lot selection. Differences against strategy FIFO remain visible.
Stock value is rounded to local cents per instrument before USD conversion.
The verified curve includes reported dividend accruals. For this supported statement
format the daily factor is closing equity divided by prior equity plus net deposits
in the denominator. The importer compares each step with the
[exported daily TWR](https://www.ibkrguides.com/reportingreference/reportguide/changeinnav_fq.htm)
and compounds the two series separately. Nonpositive denominators are rejected.
Absolute cash, NAV and cost errors must be below 0.005 in the relevant currency.
Quantities must match exactly. Each return must differ by less than one basis point.
These are adapter tolerances, not broker guarantees.

## Flex investor returns and attribution

The analysis reads one account in USD. It selects only `IBKR Flex history` rows
and uses actual statement dates through the analysis cutoff. Annual and rolling
periods begin at the prior close. Inception uses the first funding day and zero
opening equity. Position transfers, derivatives and corporate actions remain
outside the daily import contract. The original workspace curve is unchanged.

**XIRR** follows the [dated cash flow convention](https://support.microsoft.com/en-us/excel/functions/xirr-function).
Combine payments by posting date in USD. Contributions and the opening NAV are
negative, withdrawals and closing NAV positive. The rate satisfies
`sum(payment[i] / (1 + rate)^((date[i] - date[0]) / 365)) = 0` for rates above
−100%. Internal events are already reflected in NAV. The solver searches in
log-growth space and partitions the discounted sum at stationary points of a
positively scaled sum. Multiple roots, a tangent root, no root, one sign,
insufficient dates, numerical uncertainty and excessive complexity return a
null rate and an issue. Work is capped at 64 cash-flow sign changes and
`sign_changes² × dates <= 2,000,000`. The absolute XNPV residual must be at
most USD 0.00001 and relative error at most 1e-10. A short-window XIRR is
annualized and explicitly flagged. Annualized TWR is shown after 365 days.
[IBKR's MWR discussion](https://www.ibkrguides.com/portfolioanalyst/money-weighted-return-white-paper-ie.pdf)
also covers Modified Dietz. No equivalence to a PortfolioAnalyst MWR field is assumed.

**Daily attribution** reconciles changes in [statement equity](https://www.ibkrguides.com/reportingreference/reportguide/changeinnav_fq.htm)
after external flows. Value opening stocks and cash at the change in exchange rate
to obtain separate currency contributions. Translate the change in local marked
stock value less net purchases at the closing FX rate. This allocates the price
and FX interaction to price. Stocks fully sold retain a contribution. Translate
both FX legs at the close for a signed execution-to-close difference. Record
commissions, dividends, changes in dividend accruals, interest, withholding,
other fees and refunds once each. The residual is visible and must be below
USD 0.005 each day. A component's linked TWR contribution is the sum of daily
amounts divided by opening equity plus signed net funding in the denominator,
weighted by the prior day’s cumulative growth factor within the period.
Contributions reconcile to compounded TWR within one basis point. The API returns
decimal fractions for rates and contributions, USD amounts and explicitly named
`*_bps` fields in basis points.

**Costs** aggregate positive commission amounts over gross turnover by side,
month, security and execution-size band. Stock executions are grouped by their
USD value in [0,50), [50,100), [100,500) and [500,∞). The 100 bp count uses
the ledger's six-decimal local figures. FX turnover uses the absolute base leg
once per pair. Zero turnover gives a null rate. Net fees include other fees
less refunds and exclude withholding. The pre-commission P&L adds back paid
commissions only, holding every other cash flow fixed. No spread or slippage
is inferred from end-of-day marks.

## Flex benchmark and risk statistics

Use the verified daily USD Flex receipt, including the first funding day, to
reconstruct published daily TWR. Never compute drawdown on raw balances. Each
period starts with a wealth factor of 1 and compounds daily returns. Drawdown
is growth divided by its running peak minus one. Record the last high before
the deepest trough, the first recovery to that level and the current drawdown.
At inception the opening and closing points share the first date. The daily
variance share is the squared deviation from the arithmetic sample mean
divided by the sum of all squared deviations. Zero variance gives no shares.

The default USD benchmark is [Nasdaq Global Total Return](https://fred.stlouisfed.org/series/NASDAQNQGIT)
([index details](https://indexes.nasdaqomx.com/Index/Overview/NQGIT)).
[S&P 500](https://fred.stlouisfed.org/series/SP500) is an optional US price
index without dividends. The account includes cash, taxes and costs. Neither
series replicates the account's holdings. Exclude unmatched endpoints. Anchor
at the prior close for subperiods when available, otherwise at the first
joint close. Start both curves at 100 on that date. Compound all intervening
daily returns and hurdles to the next joint close. No forward-filled index
levels. Show how many observations were merged or excluded. Suppress the
comparison if an internal interval exceeds seven days or there are fewer
than two common closes. One interval is enough for cumulative returns only.
The aligned panel recomputes risk on this common grid.

For period returns `r`, the target `h` defaults to the most recent prior
[three-month US Treasury constant maturity yield](https://fred.stlouisfed.org/series/DGS3MO)
observed no later than the previous statement, strictly before first funding.
Approximate the holding return as annual percentage divided by 100 times
calendar days / 365, with one day at inception. This is a cash proxy.
Observations older than seven days at period end leave the hurdle missing.
Require complete rate coverage for both ratios. The ZERO setting explicitly
changes both targets to zero. Retrospective observations are from the
current local vintage and can reflect revisions.

- Annualized volatility is sample standard deviation of returns times √252.
- [Sharpe](https://web.stanford.edu/~wfsharpe/art/sr/SR.htm) is the arithmetic
  mean of `r - h` divided by its sample standard deviation, times √252.
- [Sortino](https://rpc.cfainstitute.org/-/media/documents/code/gips/the-sortino-ratio.pdf)
  uses the same numerator divided by the root mean square of
  `min(r - h, 0)` over **all** observations, times √252.
- Use matched simple returns for beta (covariance divided by index variance)
  and correlation. For active returns `portfolio - benchmark`, tracking error
  is annualized sample deviation and information ratio uses annualized
  mean-to-deviation scaling. The cumulative gap is a difference of compounded
  returns. Relative wealth is the ratio of terminal wealth factors minus one.
- Dispersion and ratios require at least two intervals. Zero or near-zero
  denominators leave affected ratios null. Annualization is a convention.
  Serial dependence, irregular closes and outliers can distort interpretation.

Large events use the absolute net posted flow divided by prior NAV, inclusive
of the threshold (default 20%). Exclude an opening with zero prior equity.
Actual returns retain all events. The timing scenario substitutes daily
economic P&L divided by prior NAV on large days only. A hypothetical day below
−100% invalidates that scenario. For paid stock and FX commissions, divide
the positive cost by the original flow-adjusted base and add this fraction
to the observed daily return, then compound. Both scenarios hold other inputs
and each subsequent opening balance fixed. They are separate sensitivities,
not predictions of an alternative account. Linked contributions instead use
the **actual** prior growth factor as weight. Fees on large days are part of
both breakdowns. Never add those overlapping effects. API units are decimal
fractions and USD. Multiply a return difference by 100 for percentage points.

## Legacy single-file IBKR Flex subset

Export **Activity Flex Query XML** with:

- Trades: STK only, EXECUTION detail, accountId, conid, symbol, description,
  listingExchange, tradeID (or transactionID), tradeDate, dateTime, quantity,
  buySell, tradePrice, currency, ibCommission, ibCommissionCurrency, orderReference.
- CashTransactions: transactionID, type, amount, currency, dateTime/reportDate.
  Supported types are Deposits/Withdrawals, Dividends, Payment In Lieu Of Dividends,
  Withholding Tax, Broker Interest Received/Paid and Other Fees.
- OpenPositions SUMMARY: conid, position, currency, reportDate (or statement toDate).
- CashReportCurrency: currency and endingCash; BASE_SUMMARY is not a native-currency balance.

Trade and commission currencies must match. Buy/sell direction must match signed quantity.
Unsupported trades/cash transaction types/corporate actions reject the file atomically.
Summary duplicates, corrections or fields outside this contract need normalization before
import. This legacy route rejects ChangeInNAV and CASH executions. Use daily history
for those sections. New imports store a receipt in place of raw XML. Older raw
receipts remain untouched and may conflict on re-import. No Flex token is stored.
See synthetic fixture `examples/flex-sample.xml`.
## Flex strategy performance

The input is one reconciled cash-equity Activity Flex history. The calculation
uses the same six-decimal ledger, cent-rounded local marks, daily FX, statement
calendar, as-of cutoff, benchmark and prior-known rate as the risk view. The
grouping changes attribution only. Separate projections cover strategy, sector,
industry, issuer country, currency, holding age and security. Never sum across
projections. No claim is made about tax lots, derivative positions or sectors of
ETF constituents.

### Labels and holding age

A purchase override wins over a contract override, then the original
[order reference](https://www.ibkrguides.com/reportingreference/reportguide/tradesfq.htm)
or `unallocated`. An order reference may be an operational identifier. Inspect
it before interpreting it as an investment strategy. The original owner,
contract and imported strategy determine the FIFO queue. A sale inherits the
consumed purchases' labels. Closing quantities and the sale fee are split by
matched quantity. SL indicates a possible difference from actual specific lots.
A split or transfer outside the accepted daily Flex scope still fails import.

Every close is replayed, including history before a selected subperiod.
Age means whole calendar days since purchase, evaluated on the P&L date.
Buckets are 0–6, 7–29, 30–89, 90–364 and 365+ days. A change of bucket moves
both opening capital and that day's activity together. The lifetime of a closed
position never determines how earlier returns are labelled. The lot lists
include activity through the period end to explain carry-in holdings.

### Returns and risk

* USD security profit for a lot is closing value less prior closing value, plus
  sale proceeds, less gross purchases and commissions, all translated at their
  respective dates. Each day's contract mark is rounded once, then divided
  by shares held. Contract cash distributions and withholding are assigned
  to entitled lots by share count at the last close before the ex-date when
  a matching Flex action was known at posting. Unmatched amounts remain at
  account level for age and strategy. In instrument and classification views,
  a linked contract suffices. Accrual changes remain at account level, so a
  posted dividend and a reversing accrual can affect different groups.
* Currency uses the denomination of each security, the currency of cash
  postings and opening cash FX revaluation. A conversion contributes only
  its two legs' net USD value to account items. Deposits and withdrawals
  enter the daily base, never group profit. Unassigned account cash, interest,
  fees, FX and reconciliation rounding are retained explicitly.
* Let B be prior NAV plus net external flows. Group contribution c is group
  profit / B. The very small difference between aggregate profit / B and
  reported Flex return r is included in account items. Both the unadjusted
  dollar gap and return adjustment are reported. Linked attribution sums
  c times the cumulative account growth through the prior date. It adds
  to the period TWR. API units are fractional. The desktop multiplies linked
  returns and volatility contributions by 100 for percentage points.
* The standalone stock series uses the marked security profit after commissions
  divided by opening security value plus gross purchases. It includes security
  FX, excludes cash postings and is absent on days without positive capital.
  `price_return` compounds its available observations. This convention assumes
  purchases at the start and sales at the end of each day. There are no
  intraday valuations or independently funded sleeve accounts.
* `matrix` gives pairwise Pearson correlations of those stock series on
  shared exposure days. `contribution_matrix` instead uses c on all statement
  dates, including zeros. Each cell has n and a nullable coefficient. A flat
  series or fewer than two observations gives null. Pairwise samples can differ,
  so the matrix need not be positive semidefinite. The first 64 rows in display
  order are included in each matrix. Attribution always covers every group.
* The signed ex-post risk share is Cov(c, r) / Var(r). Multiplying by the
  annualized sample volatility of r gives additive volatility contributions.
  This follows the covariance decomposition of [portfolio volatility](https://portfoliooptimizationbook.com/book/11.3-risk-contributions.html)
  using realized daily contributions as the component series. Risk shares can be
  negative or exceed one. Zero account variance yields null. The sensitivity
  column drops the first observation with maximum squared deviation from the
  mean and re-estimates both means, covariance and variance. The actual history
  stays unchanged. This check is descriptive and has no causal interpretation.
* Trailing [Sharpe ratios](https://web.stanford.edu/~wfsharpe/art/sr/SR.htm)
  use mean daily excess return divided by its sample standard deviation times
  sqrt(252). Rolling beta is covariance with benchmark returns divided by their
  variance. Windows require 20, 60, 120 or 252 consecutive valid observations
  inside the selected period. Beta intervals end on exact common closes and
  compound intervening statement days. Missing exposure breaks a series.
  No partial estimates, stale captures or zero fills are shown. A group with
  fewer exposed days than the window has an empty rolling array.

Classification files use a contemporary, local reference snapshot. Issuer
country is separate from listing venue and quotation currency. Neither country
nor industry represents revenue geography. Coverage, label overrides and
classification revisions are retrospective, with no point-in-time guarantee.

## Flex return drivers

Use the verified daily cash-equity Flex history, in USD, with the selected
year or trailing period ending on a statement date. Stocks include exchange
traded funds carried as STK. Cash can be negative. Published curves,
classifications and policy assumptions are retrospective. Never infer
ability, historical investability or future losses from a single fit.

### Daily accounting and active returns

The absolute view covers every selected daily TWR observation. Daily sources
are the existing performance sources divided by opening NAV plus external
flow, linked by prior account growth. This includes the funding date. The
absolute price term includes price/FX interaction. FX on prior securities,
FX on prior cash, and the difference between currency execution and close
appear separately. Amounts and linked percentages answer different questions.

For relative returns require an opening report and common closes for the
global total return index, global price index and all 11 industry price
indices at both ends of each interval. Trim unavailable ends explicitly.
An internal hole, nonpositive opening NAV or missing exit price blocks the
relative decomposition. No interpolation or substitution of an execution
price for a close. Observe end-of-day position marks first. For fully sold
stocks take `closePrice` from the matched Flex execution in the private
metadata. Rerun `strategy_metadata.py` when extending the XML history.
Do not use the subsequent closing portfolio as the opening portfolio.

Let N be prior NAV, B = N + external net flow, P the frozen opening quantities'
local price change valued at opening FX, and C their price/FX cross.
Round each holding to local cents before currency translation. For each
sector use opening market value divided by N as actual weight w. Carry
all remaining weight as cash and accruals. Compute sector price return r
from those same opening positions. The account reconciliation includes

- the price denominator adjustment P/B − P/N,
- the price/FX cross C/B and trading difference (reported price P&L − P − C)/B,
- security and cash FX, FX execution, dividends, changes in accruals, taxes,
  interest, commissions, other fees net of refunds, and statement rounding.

Trading differences include end-of-day marks relative to actual fills.
No quote-based slippage, trade intent or order-time benchmark is inferred.
Opening weights can be large if a cash balance is negative. Changing B after
a large withdrawal can greatly amplify daily contributions even with small
dollar changes.

**Global comparison.** Let G be Nasdaq Global Total Return, M its price
counterpart and b each matched industry price return. Start with G, add
M − G, (stock weight − 1) × M, then sum w(b − M) and w(r − b) over classified
sectors. Unclassified and fund price differences use M as a broad proxy
in a separate item. Add the account reconciliation above. The result is
daily account TWR. USD industry benchmarks embed currency moves of their
own constituents. The explicit FX rows measure the account's translation
and execution only.

**Policy comparison.** The chosen stock fraction is divided equally between
11 industry price indices each day. The rest is zero-return USD cash.
The default stock fraction is 100%. The classification crosswalk is approximate
and uses the Nasdaq industry groups listed in [data sources](third-party.md#optional-return-drivers).
Historical official constituent weights are unavailable. For policy weights W
and daily policy return H = sum(Wb), use the three-effect
[Brinson–Fachler decomposition](https://www.cfainstitute.org/sites/default/files/-/media/documents/book/rf-lit-review/2019/rflr-performance-attribution.pdf).

| Component | Daily effect by sector |
| --- | --- |
| Allocation | (w − W)(b − H) |
| Selection | W(r − b) |
| Interaction | (w − W)(r − b) |

For an unheld sector use r = b. For cash use r = b = 0. For unclassified
and fund holdings use W = 0 and r = b = M, and keep their observed price
difference outside selection. The sum of selection and interaction uses
actual weights. Account reconciliation and the unclassified price
difference are explicit extras. Do not mix the global and policy components.

To aggregate a daily active effect, multiply it by portfolio growth strictly
before that day and the applicable benchmark growth strictly after it.
Linked effects sum to the compound portfolio return minus compound benchmark
return. The displayed average opening weights are descriptive. A separate
influence view deletes the same largest absolute departure from mean account
return from each series and relinks all remaining days. Ties use the first
observation. This view preserves subsequent actual balances, fees and refunds.
It does not estimate what the investor would have done without a withdrawal.

### Daily factor exposures

Match exact statement dates with the Kenneth French developed-market
[five factors](https://mba.tuck.dartmouth.edu/pages/faculty/ken.french/Data_Library/f-f_5developed.html)
and [momentum](https://mba.tuck.dartmouth.edu/pages/faculty/ken.french/Data_Library/f-f_developed_daily_mom.html).
Convert the published percentages once to fractions, excluding missing
sentinels. Fit excess return over the supplied RF on a daily intercept,
Mkt-RF, SMB, HML, RMW, CMA and WML. Use account TWR or P divided by opening
stock value on days with complete marks and positive opening stock value.
The latter removes the account's currency translation and trade effects,
but compares local price changes with USD factors including distributions.
This is a sensitivity diagnostic. Only compound matched days. The account
sensitivity fit omits the largest absolute departure from mean raw return
within the factor sample, which can differ from the attribution sample.

The implementation requires 30 rows, a nonconstant response and independent
columns. It uses scaled QR with a second orthogonalization pass, HC1 covariance
with n/(n−7) correction, t ratios when standard errors are nonzero, ordinary
and adjusted R², and residual volatility scaled by sqrt(252). HC1 handles
heteroskedasticity only. For each fitted term, RF and residual, multiply daily
effects by preceding observed sample wealth and sum. The daily intercept
is not annualized. Unexplained variation can include timing, cash, FX,
classification and data differences.

### Portfolio stress

Use final quantities and signed currency cash balances, after reconciling to
reported NAV including dividend accruals. For value V, price change h and
change f in USD per local unit, reprice to V(1+h)(1+f). Show Vh, Vf and Vhf
separately. Set h = 0 for cash and f = 0 for USD. Keep accruals and the
small reconciliation difference fixed. The net change is added to reported
NAV. Percentage change is unavailable at zero NAV.

Presets use a 20% equity decline, a 10% foreign-currency decline, both,
and a replay of industry price moves on the lowest global price return in
the matched intervals (broad price proxy for unmatched positions, flat FX).
Replay needs a usable common interval. The default custom scenario is −10%
equity and −5% FX. Explicit custom inputs use zero for omitted broad shocks.
Individual overrides replace industry overrides which replace the equity
shock. Currency overrides replace the general FX shock. These are deterministic
scenarios with no derivatives, margin calls, liquidity, trades or probability model.

## Flex risk budgets

All observations use the selected period through its last available Flex
statement. Rates and component effects are fractions in the API. The native
view converts them to percent or percentage points. Monetary fields are USD.

### Two distinct samples

- History uses the reported daily account TWR. Daily group returns are the
  additive contributions used in strategy analysis, including the account
  bucket. Their sum is checked against every return. This describes the
  exposures held at the time, including changing cash, costs and flows.
  Classification and labels are applied retrospectively. Large withdrawals
  can make the daily return extremely sensitive to the flow convention.
  Intraday values are unavailable. Keep that day in all primary results.
- Snapshot applies **fixed final weights** (signed market value divided by
  ending NAV) to every complete consecutive statement interval. Stocks use
  the corresponding Nasdaq global sector USD price index or the broad price
  index for an unmatched sector. Non-USD cash uses the percentage change in
  USD per unit of its currency. Do not apply a second FX move to a USD index.
  USD cash and accruals are held constant. Require positive NAV and at least
  one exposed holding. Skip an interval when either endpoint of any required
  series is missing. Return the mapping, weights and omitted count.
  This replay omits individual stock surprises, dividends, changes in shares
  and financing. It cannot serve as realized performance or a forecast.

### Tail and contribution conventions

For n returns r and confidence p, use the ascending loss series L = −r.
One-day VaR is the observation at one-based rank ceil(np). Expected
Shortfall averages the largest n(1−p) losses. Use fractional mass at the
boundary and split the remaining mass evenly across all identical boundary
losses. Normalize total weight to one. Keep signed values. With less than one
tail observation both metrics are unavailable. With only a few observations
they are particularly sensitive to outliers. Monetary amounts apply these
fractions to positive ending NAV. Annualized volatility is the sample
standard deviation times √252. No square-root scaling is applied to VaR or ES.

For additive component returns c, the volatility share is cov(c,r)/var(r).
Multiply by annualized volatility for its contribution. The ES contribution
is the negative average of c under the **portfolio's** tail weights.
Divide by strictly positive ES for its share. No share is reported for
effectively zero volatility or nonpositive ES, respectively. Offsetting
positions can have negative shares. Each gap is share minus target.
Targets default to equal shares across displayed groups, including the
account bucket when present. They describe a comparison chosen by the
operator. No allocation, rebalancing, execution or optimality is inferred.

The influence view removes the observation farthest from the arithmetic
mean (first in a tie) and recomputes risk. Its variance share is that
day's squared deviation divided by the full sum of squared deviations.
For actual returns only, estimate the specified VaR on the **prior** 250
statement days and count a breach when the next loss strictly exceeds it.
The first 250 observations are excluded from the test denominator. There
is no backtest on the fixed ending portfolio with hindsight.

### Rolling exposures

Fit the same developed-market six-factor regression as the return drivers
on each complete trailing window of 30, 60, 120 or 252 statement days.
Use account TWR or the frozen beginning stock basket's local price return,
less the factor series' risk-free rate. Missing factors, absent stock exposure
or missing marks break the affected series. An unidentifiable window has no
estimate. No values are carried forward. The latest valid fit may predate
the selected close. Each valid point includes seven coefficients, HC1
standard errors, t statistics when defined, R², adjusted R² and annualized
residual volatility. Overlapping windows are dependent. Updated reference
data can revise historical fits.

### Joint scenario

Only closing stocks and cash come from the ledger. Hypothetical European
options on USD holdings are valued with continuous rates and dividend
yields, annualized volatility and calendar days divided by 365. The four
stages are inception, equity and FX, full option repricing including elapsed
time, then a proportional change in margin requirements. Each is measured
from inception. Keep accruals and reconciliation differences unchanged.
For foreign stocks the equity and FX change includes their product once.

Let P be signed premium and V the new signed option value, both including
quantity and multiplier. Cash pays P and receives an option worth P at
inception. Option P&L is V − P. NAV changes by stock, FX and option P&L.
At expiry use intrinsic value immediately before settlement. Do not simulate
exercise, early assignment, settlement, trading costs, interest earned on
premium, liquidity or an evolving volatility surface. The diagnostic
approximation sums delta × spot change, half gamma × squared spot change,
vega and rho per percentage point and theta per elapsed day. Residual equals
full repricing P&L minus that approximation. The net stock and option delta
is dollar exposure. Gamma times squared spot divided by two is the
coefficient for a squared proportional price movement.

For a **manual securities-account scenario** start with equity with loan
value (ELV) before the hypothetical legs. Add stock and FX P&L, subtract P,
add the chosen fraction of each positive option value, and deduct each
short liability in full. Apply the margin multiplier to baseline plus
explicit additional initial and maintenance requirements separately.
Available funds equal stressed ELV less initial margin. Excess liquidity
equals stressed ELV less maintenance margin. A shortfall is the positive
amount by which either requirement exceeds ELV. Leave every margin result
null without supplied assumptions. These inputs are never inferred from
NAV or a different day's gateway session. Real portfolio offsets,
concentration, product rules and liquidation decisions remain unknown.
See [sources](third-party.md#risk-and-option-methods) and
[API fields](architecture.md#risk-budget-api).
