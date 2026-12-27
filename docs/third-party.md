# Third-party code and data

ReachTerminal code: MIT, copyright ZeroMatrixTech.

Runtime and build dependencies include GTK 3, Cairo, cpp-httplib (MIT), nlohmann/json (MIT),
PostgreSQL/libpq (PostgreSQL License), libcurl (curl license), OpenSSL (Apache-2.0 for 3.x),
libxml2 (MIT), CMake and Ninja. Source distributions omit system packages.
The optional Ubuntu x86_64 `--local-libs` package includes copies of libpq.so.5
and libcpp-httplib.so.0.26 with the package notices under `licenses/`.
Consult the exact installed versions' license notices when distributing binaries.
`.local/deps/` on the initial development machine is ignored local package extraction.

`examples/demo.json` is synthetic project-created data and is covered by the project license.
Its company names, prices, filings and news are fictional. Real public sources and user imports
are not included in Git. Public accessibility alone does not authorize redistribution.

The optional benchmark refresh retrieves [Nasdaq Global Total Return](https://fred.stlouisfed.org/series/NASDAQNQGIT)
from Nasdaq, [S&P 500](https://fred.stlouisfed.org/series/SP500) from S&P Dow Jones Indices
and [DGS3MO](https://fred.stlouisfed.org/series/DGS3MO) from the Board of Governors of
the Federal Reserve System via FRED, Federal Reserve Bank of St. Louis. Each
provider's terms apply. Index observations remain in the local user cache.
The packages contain no real reference observations.

Reference documentation consulted:

- SEC CompanyFacts: https://www.sec.gov/search-filings/edgar-application-programming-interfaces
- IBKR Flex configuration: https://www.interactivebrokers.com/docs/web-api/flex-web-service/client-portal-configuration
- IBKR market subscriptions: https://www.interactivebrokers.com/docs/general/market-data-subscriptions/introduction

DeepSeek was used for independent accounting/fundamental contracts and source review.
Returned claims and numeric examples were independently checked; incorrect claims were
rejected. Core implementation, integration, fixtures and verification were authored and
performed by the primary agent. Private management journals and API responses are not
included in the repository. No user account data was sent to DeepSeek.

- World Bank WDI API: https://datahelpdesk.worldbank.org/knowledgebase/articles/898581-api-basic-call-structures
- Federal Reserve RSS: https://www.federalreserve.gov/feeds/feeds.htm
- IBKR portfolio summary: https://www.interactivebrokers.com/docs/web-api/api-reference/trading/trading-portfolio/get-portfolio-summary

Release archives include source and synthetic fixtures only; fetched public observations and account summaries remain outside the source package.
### Optional classification cache

[FinanceDatabase](https://github.com/JerBouma/FinanceDatabase) provides
exchange-level public equity reference files. The optional helper fetches
NMS, NGM, NCM, NYQ and GER from the project's public database tree. The
files remain outside source and binary archives. Consult the project's
terms and underlying provider terms before redistributing any data.
Use a unique sector/industry pair on ISIN and currency. For ADRs without
that match, require CUSIP, ticker, currency and first issuer name word.
Conflicts and unsupported stocks remain unknown. Funds are not looked through.
Issuer country, contract and cash event links are taken locally from
[Flex trades](https://www.ibkrguides.com/reportingreference/reportguide/tradesfq.htm)
and [cash transactions](https://www.ibkrguides.com/reportingreference/reportguide/cash%20transactionsfq.htm).

### Optional return drivers

The helper downloads the [Nasdaq Global Index](https://fred.stlouisfed.org/series/NASDAQNQGI)
and 11 global industry price series (for example
[Technology](https://fred.stlouisfed.org/series/NASDAQNQG10)) from Nasdaq via
FRED. Series use the NASDAQNQG prefix and suffixes 10, 15, 20, 30, 35, 40,
45, 50, 55, 60 and 65. The policy is a ReachTerminal assumption. It does
not reconstruct index constituent weights. Daily developed-market
[five factors](https://mba.tuck.dartmouth.edu/pages/faculty/ken.french/Data_Library/f-f_5developed.html)
and [momentum](https://mba.tuck.dartmouth.edu/pages/faculty/ken.french/Data_Library/f-f_developed_daily_mom.html)
come from the Kenneth R. French Data Library. Use is subject to provider
terms. The helper downloads whole public series and never opens Flex or the
database. No downloaded observations are included in the repository or
packages. The three-effect attribution follows the Brinson–Fachler
framework described in [CFA Institute's Performance Attribution](https://www.cfainstitute.org/sites/default/files/-/media/documents/book/rf-lit-review/2019/rflr-performance-attribution.pdf).

### Risk and option methods

The volatility allocation uses [component risk contributions](https://bookdown.org/compfinezbook/introFinRbook/Risk-Budgeting.html).
For discrete tail mass see [Acerbi and Tasche on Expected Shortfall](https://arxiv.org/abs/cond-mat/0105191).
The joint scenarios use European options with a continuous dividend yield
([Black–Scholes model](https://www.columbia.edu/~mh2078/FoundationsFE/BlackScholes.pdf)).
For securities account definitions see [IBKR available funds and excess liquidity](https://www.interactivebrokers.com/support/faq/content/difference-between-excess-liquidity-available-28216468)
and [IBKR margin terms](https://www.interactivebrokers.com/support/faq/content/key-margin-definitions-1163245755).
Requirements and collateral haircuts are scenario inputs. The calculations
cannot predict IBKR house margin, portfolio offsets or liquidation.
