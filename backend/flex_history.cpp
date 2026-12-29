#include "flex_history.hpp"
#include "imports.hpp"
#include <charconv>
namespace reach {
namespace {
using Node = xmlNode *;
using Amounts = std::map<std::string, long double>;
constexpr auto source_name = "IBKR Flex history";
constexpr long double tolerance = 0.005L; // half a cent in the reported currency
std::string attr(Node n, const char *k) {
    auto s = flex_prop(n, k);
    require(!s.empty() && s.size() <= 2000, std::string("Missing or invalid Flex field: ") + k);
    return s;
}
std::string tag(Node n) {
    return reinterpret_cast<const char *>(n->name);
}
std::vector<Node> children(Node n, const std::string &expected = "") {
    std::vector<Node> rows;
    for (auto x = n->children; x; x = x->next)
        if (x->type == XML_ELEMENT_NODE) {
            require(expected.empty() || tag(x) == expected, "Unexpected Flex row in " + tag(n));
            rows.push_back(x);
        }
    return rows;
}
std::string day(Node n, const char *k = "reportDate") {
    auto s = attr(n, k);
    require(s.size() == 8 && s.find_first_not_of("0123456789") == std::string::npos,
            "Use YYYYMMDD Flex dates");
    return normalized_date(s);
}
long double amount(Node n, const char *k) {
    auto s = attr(n, k);
    long double value = 0;
    auto end = s.data() + s.size();
    auto r = std::from_chars(s.data(), end, value, std::chars_format::fixed);
    require(r.ec == std::errc{} && r.ptr == end && std::isfinite(value) && std::abs(value) < 9e12L,
            std::string("Invalid Flex number: ") + k);
    return value;
}
// Round once at the six-decimal ledger boundary. Quantity and price must be representable exactly.
std::string fixed(long double v) {
    require(std::isfinite(v) && std::abs(v) < 9e12L, "Flex number outside ledger range");
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6) << std::round(v * scale) / scale;
    return s.str();
}
std::string ccy(Node x) {
    auto c = attr(x, "currency");
    currency(c);
    return c;
}
void close_enough(long double delta, const std::string &message, long double limit = tolerance) {
    require(std::isfinite(delta) && std::abs(delta) < limit, message);
}
struct Day {
    std::map<std::string, Node> sections, balances, holdings;
    Node equity = nullptr, nav = nullptr;
    Amounts rates{{"USD", 1}}, fees, fx_fees;
    long double flow = 0;
    long double rate(const std::string &c) const {
        auto i = rates.find(c);
        require(i != rates.end() && i->second > 0, "Missing daily conversion to USD");
        return i->second;
    }
};
struct History {
    json data = empty_data();
    std::string account;
    std::map<std::string, Day> calendar;
    std::set<std::string> events, currencies;
    std::map<std::string, std::pair<std::string, std::string>> instruments;
    int fx_count = 0, transaction_count = 0, fee_adjustments = 0, specific_lots = 0, sales = 0;
    void read(Node root, const std::string &mode) {
        require(root && tag(root) == "FlexQueryResponse" && attr(root, "type") == "AF",
                "Expected an Activity Flex XML response");
        auto container = children(root, "FlexStatements");
        require(container.size() == 1, "Expected FlexStatements");
        auto statements = children(container.front(), "FlexStatement");
        require(!statements.empty(), "Empty Flex history file");
        for (auto s : statements) {
            auto a = attr(s, "accountId");
            flex_account(mode, a);
            if (account.empty())
                account = a;
            require(a == account, "Use only one Flex account");
            auto date = day(s, "toDate");
            require(date == day(s, "fromDate") && !calendar.contains(date),
                    "Expected non-overlapping daily Flex statements");
            auto &d = calendar[date];
            for (auto group : children(s)) {
                auto name = tag(group);
                require(d.sections.emplace(name, group).second, "Duplicate Flex section");
                for (auto row : children(group)) {
                    auto owner = flex_prop(row, "accountId");
                    require(owner.empty() || owner == account, "Mixed Flex accounts");
                    require(children(row).empty(), "Nested Flex rows are not supported");
                }
            }
            for (auto k :
                 {"EquitySummaryInBase", "ChangeInNAV", "CashReport", "OpenPositions", "Trades",
                  "CorporateActions", "CashTransactions", "Transfers", "ConversionRates"})
                require(d.sections.contains(k), std::string("Missing daily section: ") + k);
            require(d.sections.size() == 9,
                    "Unsupported Flex section; use the daily history template");
            require(children(d.sections.at("CorporateActions")).empty() &&
                        children(d.sections.at("Transfers")).empty(),
                    "Corporate actions or transfers require manual review; no history written");
            d.nav = d.sections.at("ChangeInNAV");
            require(attr(d.nav, "accountId") == account && ccy(d.nav) == "USD" &&
                        day(d.nav, "toDate") == date && day(d.nav, "fromDate") == date &&
                        children(d.nav).empty(),
                    "Invalid daily USD ChangeInNAV");
            for (auto e :
                 children(d.sections.at("EquitySummaryInBase"), "EquitySummaryByReportDateInBase"))
                if (day(e) == date) {
                    require(!d.equity && ccy(e) == "USD",
                            "Expected one closing USD equity summary");
                    d.equity = e;
                }
            require(d.equity, "Missing closing equity summary");
            for (auto r : children(d.sections.at("ConversionRates"), "ConversionRate")) {
                require(day(r) == date && attr(r, "toCurrency") == "USD",
                        "Invalid FX observation day or base");
                auto c = attr(r, "fromCurrency");
                require(d.rates.emplace(c, amount(r, "rate")).second, "Duplicate conversion rate");
            }
            for (auto r : children(d.sections.at("CashReport"), "CashReportCurrency")) {
                if (attr(r, "currency") == "BASE_SUMMARY")
                    continue;
                auto c = ccy(r);
                require(attr(r, "levelOfDetail") == "Currency" && day(r, "toDate") == date &&
                            day(r, "fromDate") == date && d.balances.emplace(c, r).second,
                        "Expected one native cash balance per day and currency");
                currencies.insert(c);
            }
            require(!d.balances.empty(), "Missing currency cash rows");
        }
    }
    void emit(const std::string &kind, json v) {
        v["account"] = account;
        v["source"] = source_name;
        v["source_url"] = "manual:ibkr-flex-history";
        data[kind].push_back(std::move(v));
    }
    void flow(const std::string &id, const std::string &date, const std::string &c, long double v,
              const std::string &kind, const std::string &transfer = "") {
        json row = {{"id", id},      {"date", date},       {"strategy", "unallocated"},
                    {"currency", c}, {"amount", fixed(v)}, {"kind", kind}};
        if (!transfer.empty())
            row["transfer_id"] = transfer;
        emit("cashflows", std::move(row));
    }
    void cash(const std::string &date, Day &d) {
        for (auto t : children(d.sections.at("CashTransactions"), "CashTransaction")) {
            auto c = ccy(t), type = attr(t, "type"),
                 key = "ibkr-cash:" + account + ":" + attr(t, "transactionID");
            require(day(t) == date && d.balances.contains(c) && events.insert(key).second,
                    "Inconsistent cash posting or duplicate transaction");
            auto v = amount(t, "amount");
            std::string kind;
            if (type == "Deposits/Withdrawals") {
                kind = v > 0 ? "deposit" : "withdrawal";
                d.flow += v * d.rate(c);
            } else if (type == "Dividends" || type == "Payment In Lieu Of Dividends")
                kind = "dividend";
            else if (type == "Withholding Tax")
                kind = "tax";
            else if (type == "Broker Interest Received" || type == "Broker Interest Paid")
                kind = "interest";
            else if (type == "Other Fees")
                kind = v > 0 ? "fee_refund" : "fee";
            else
                throw std::runtime_error("Unsupported cash transaction in Flex history");
            flow(key, date, c, v, kind);
            ++transaction_count;
        }
    }
    void trade(const std::string &date, Day &d, Node t, int seq) {
        auto c = ccy(t), category = attr(t, "assetCategory"),
             key = "ibkr:" + account + ":" + attr(t, "tradeID");
        require(events.insert(key).second && day(t) == date && day(t, "tradeDate") == date &&
                    d.balances.contains(c),
                "Inconsistent trade date, cash coverage or duplicate execution");
        require(attr(t, "levelOfDetail") == "EXECUTION" &&
                    attr(t, "transactionType") == "ExchTrade" && amount(t, "multiplier") == 1 &&
                    amount(t, "taxes") == 0,
                "Only untaxed STK and CASH exchange executions are supported");
        auto q = amount(t, "quantity"), proceeds = amount(t, "proceeds"),
             commission = amount(t, "ibCommission");
        auto sym = attr(t, "symbol"), fee_ccy = attr(t, "ibCommissionCurrency");
        require(q != 0 && attr(t, "buySell") == (q > 0 ? "BUY" : "SELL") && commission <= 0,
                "Invalid execution sign");
        if (category == "CASH") {
            require(sym.size() == 7 && sym.substr(3) == "." + c &&
                        d.balances.contains(sym.substr(0, 3)),
                    "Expected two quoted currency legs");
            flow(key + ":base", date, sym.substr(0, 3), q, "fx_transfer", key);
            flow(key + ":quote", date, c, proceeds, "fx_transfer", key);
            if (commission != 0)
                d.fx_fees[fee_ccy] += commission;
            ++fx_count;
            return;
        }
        require(category == "STK" && c == fee_ccy,
                "Expected STK execution with same-currency commission");
        close_enough(q * amount(t, "tradePrice") + proceeds, "Trade gross mismatch", 0.000001L);
        close_enough(proceeds + commission - amount(t, "netCash"), "Trade net cash mismatch",
                     0.000001L);
        auto cost = amount(t, "cost");
        require(q > 0 ? cost > 0 : cost <= 0, "Invalid signed broker lot cost");
        close_enough(proceeds + commission + cost - (q < 0 ? amount(t, "fifoPnlRealized") : 0),
                     "Broker trade cost does not reconcile", 0.00001L);
        auto ins = "ibkr:" + attr(t, "conid");
        auto identity = std::make_pair(sym, c);
        if (instruments.emplace(ins, identity).second) {
            auto exchange = flex_prop(t, "listingExchange");
            data["instruments"].push_back({{"id", ins},
                                           {"symbol", sym},
                                           {"name", attr(t, "description")},
                                           {"currency", c},
                                           {"exchange", exchange.empty() ? "UNKNOWN" : exchange},
                                           {"country", "Unknown"},
                                           {"sector", "Unknown"},
                                           {"asset_class", "STK"}});
        }
        require(instruments.at(ins) == identity, "Contract changed symbol or currency");
        auto notes = ";" + flex_prop(t, "notes") + ";";
        bool specific = q < 0 && notes.find(";SL;") != std::string::npos;
        specific_lots += specific;
        sales += q < 0;
        d.fees[c] += commission;
        auto strategy = flex_prop(t, "orderReference");
        emit("trades", {{"id", key},
                        {"date", date},
                        {"sequence", seq},
                        {"instrument", ins},
                        {"currency", c},
                        {"strategy", strategy.empty() ? "unallocated" : strategy},
                        {"quantity", flex_decimal(attr(t, "quantity"))},
                        {"price", flex_decimal(attr(t, "tradePrice"))},
                        {"fee", fixed(-commission)},
                        {"broker_cost", attr(t, "cost")},
                        {"specific_lot", specific}});
    }
    // CASH execution commissions can be quoted in USD but booked in the funding currency.
    // Subtract separately booked STK fees, then require an independent USD match. Never
    // manufacture balancing entries from closing balances.
    void settle(const std::string &date, Day &d) {
        Amounts posted;
        long double expected = 0, actual = 0;
        for (auto &[c, n] : d.fx_fees)
            expected += n * d.rate(c);
        for (auto &[c, r] : d.balances) {
            auto delta = amount(r, "commissions") - d.fees[c];
            if (std::abs(delta) > 0.0000005L) {
                require(delta < 0 && !d.fx_fees.empty(), "Unexplained broker commission");
                posted[c] = delta;
                actual += delta * d.rate(c);
            }
            emit("reconciliations", {{"id", "ibkr-cashcheck:" + account + ":" + c + ":" + date},
                                     {"date", date},
                                     {"currency", c},
                                     {"cash", fixed(amount(r, "endingCash"))}});
        }
        require(posted.empty() == d.fx_fees.empty(), "Missing booked FX fee");
        close_enough(actual - expected, "Cash report and execution fees disagree", 0.00001L);
        for (auto &[c, n] : posted) {
            if (!d.fx_fees.contains(c))
                ++fee_adjustments;
            flow("ibkr-fxfee:" + account + ":" + date + ":" + c, date, c, n, "fee");
        }
    }
    void normalize() {
        std::string prev;
        for (auto &[date, d] : calendar) {
            if (!prev.empty()) {
                auto next = reach::date(prev) + std::chrono::days(1);
                while (std::chrono::weekday(next).iso_encoding() > 5)
                    next += std::chrono::days(1);
                require(reach::date(date) <= next, "Gap in weekday Flex statements before " + date);
            }
            prev = date;
            for (auto &[c, _] : d.balances) {
                if (c == "USD")
                    continue;
                auto rate = d.rate(c);
                close_enough(rate - std::round(rate * scale) / scale,
                             "FX precision exceeds ledger support", 1e-12L);
                emit("fx", {{"id", "ibkr-rate:" + c + ":" + date},
                            {"date", date},
                            {"base", "USD"},
                            {"currency", c},
                            {"rate", fixed(rate)}});
            }
            cash(date, d);
            auto trades = children(d.sections.at("Trades"), "Trade");
            auto order = [](Node n) {
                auto time = attr(n, "dateTime"), tid = attr(n, "tradeID");
                require(time.size() == 15 && time[8] == ';' &&
                            time.substr(9).find_first_not_of("0123456789") == std::string::npos &&
                            tid.find_first_not_of("0123456789") == std::string::npos,
                        "Invalid Flex execution ordering fields");
                return std::tuple(time, tid.size(), tid);
            };
            std::sort(trades.begin(), trades.end(),
                      [&](Node a, Node b) { return order(a) < order(b); });
            int seq = 0;
            for (auto t : trades) {
                (void)order(t);
                trade(date, d, t, ++seq);
            }
            settle(date, d);
            for (auto x : children(d.sections.at("OpenPositions"), "OpenPosition")) {
                auto c = ccy(x), i = "ibkr:" + attr(x, "conid");
                require(day(x) == date && attr(x, "assetCategory") == "STK" &&
                            attr(x, "levelOfDetail") == "SUMMARY" &&
                            d.holdings.emplace(i, x).second && d.balances.contains(c) &&
                            instruments.contains(i) &&
                            instruments.at(i) == std::make_pair(attr(x, "symbol"), c) &&
                            amount(x, "position") > 0,
                        "Unmatched, duplicate or unsupported closing position");
                emit("quotes", {{"id", "ibkr-eod:" + i + ":" + date},
                                {"date", date},
                                {"currency", c},
                                {"instrument", i},
                                {"price", flex_decimal(attr(x, "markPrice"))},
                                {"status", "eod"}});
                emit("reconciliations", {{"id", "ibkr-position:" + account + ":" + i + ":" + date},
                                         {"date", date},
                                         {"instrument", i},
                                         {"currency", c},
                                         {"quantity", flex_decimal(attr(x, "position"))},
                                         {"cost_basis", fixed(amount(x, "costBasisMoney"))},
                                         {"cost_price", fixed(amount(x, "costBasisPrice"))}});
            }
        }
        require(transaction_count > 0, "No cash history; include opening deposits");
    }
    json audit() {
        json series = json::array(), latest = json::array();
        Amounts basis, previous_cash;
        std::set<std::string> specified;
        long double last_nav = 0, last_report = 0, reported = 1, linked = 1, net = 0, worst = 0;
        std::string worst_date;
        long double max_cash = 0, max_cost = 0, max_avg = 0, max_nav = 0, max_twr = 0, max_fifo = 0;
        int n_cash = 0, n_pos = 0, n_fifo = 0, final_fifo = 0;
        auto observe = [&](const std::string &date, const auto &positions, const auto &balances) {
            auto &d = calendar.at(date);
            long double cash_base = 0, stock_base = 0;
            auto check = [&](long double delta, long double &peak, const std::string &item) {
                close_enough(delta, "Flex " + item + " discrepancy at " + date);
                peak = std::max(peak, std::abs(delta));
            };
            for (auto &[c, x] : d.balances) {
                ++n_cash;
                check(previous_cash[c] - amount(x, "startingCash"), max_cash, "opening cash");
                auto it = balances.find({account, c});
                auto balance =
                    it == balances.end() ? 0.L : static_cast<long double>(it->second) / scale;
                check(balance - amount(x, "endingCash"), max_cash, "closing cash");
                previous_cash[c] = balance;
                cash_base += balance * d.rate(c);
            }
            for (const auto &[key, v] : balances)
                require(!v || d.balances.contains(key.second), "Unreported ledger currency");
            for (auto t : children(d.sections.at("Trades"), "Trade"))
                if (attr(t, "assetCategory") == "STK") {
                    auto i = "ibkr:" + attr(t, "conid");
                    basis[i] += amount(t, "cost");
                    if ((";" + flex_prop(t, "notes") + ";").find(";SL;") != std::string::npos)
                        specified.insert(i);
                }
            std::map<std::string, Money> quantities, fifo;
            for (const auto &[key, p] : positions) {
                auto i = std::get<1>(key);
                require(!p.qty || d.holdings.contains(i), "Unreported ledger position");
                quantities[i] = add(quantities[i], p.qty);
                for (const auto &lot : p.lots)
                    fifo[i] = add(fifo[i], lot.cost);
            }
            for (auto &[i, v] : basis)
                if (!quantities[i]) {
                    close_enough(v, "Closed broker lot has residual cost");
                    v = 0;
                    specified.erase(i);
                }
            latest = json::array();
            final_fifo = 0;
            for (auto &[i, x] : d.holdings) {
                ++n_pos;
                require(quantities[i] == decimal(flex_decimal(attr(x, "position"))),
                        "Flex quantity discrepancy at " + date);
                auto q = amount(x, "position"), cost = amount(x, "costBasisMoney"),
                     avg = amount(x, "costBasisPrice");
                auto local = static_cast<long double>(fifo[i]) / scale;
                check(basis[i] - cost, max_cost, "broker basis");
                check(basis[i] / q - avg, max_avg, "average cost");
                auto delta = local - cost;
                if (std::abs(delta) >= tolerance) {
                    ++n_fifo;
                    ++final_fifo;
                }
                max_fifo = std::max(max_fifo, std::abs(delta));
                // IBKR rounds the marked value of each position in local currency before
                // translation.
                auto mv =
                    prorate(product(quantities[i], decimal(flex_decimal(attr(x, "markPrice")))),
                            100, scale) /
                    100.L;
                close_enough(mv - amount(x, "positionValue"), "Position value mismatch");
                stock_base += mv * d.rate(ccy(x));
                latest.push_back({{"symbol", attr(x, "symbol")},
                                  {"currency", ccy(x)},
                                  {"quantity", q},
                                  {"broker_cost", cost},
                                  {"broker_average", avg},
                                  {"trade_cost", basis[i]},
                                  {"fifo_cost", local},
                                  {"fifo_difference", delta},
                                  {"specific_lot", specified.contains(i)}});
            }
            auto accrual = amount(d.equity, "dividendAccruals");
            auto start = amount(d.nav, "startingValue"), end = amount(d.nav, "endingValue");
            auto nav = cash_base + stock_base + accrual;
            close_enough(start - last_report, "Flex starting NAV is not continuous or not zero",
                         0.000001L);
            close_enough(d.flow - amount(d.nav, "depositsWithdrawals"),
                         "External flows do not reconcile");
            close_enough(cash_base - amount(d.equity, "cash"), "Equity cash mismatch");
            close_enough(stock_base - amount(d.equity, "stock"), "Equity stock mismatch");
            close_enough(end - amount(d.equity, "total"), "Ending equity mismatch");
            check(nav - end, max_nav, "NAV");
            long double denom = last_nav + d.flow;
            require(denom > 0 && end >= 0, "Nonpositive daily base; cannot verify linked returns");
            auto step = nav / denom - 1, twr = amount(d.nav, "twr") / 100;
            require(twr >= -1, "Invalid daily return");
            close_enough(step - twr, "Daily return convention or precision mismatch at " + date,
                         0.0001L);
            max_twr = std::max(max_twr, std::abs(step - twr));
            if (worst_date.empty() || twr < worst) {
                worst = twr;
                worst_date = date;
            }
            net += d.flow;
            reported *= 1 + twr;
            linked *= 1 + step;
            require(std::isfinite(static_cast<double>(reported)) &&
                        std::isfinite(static_cast<double>(linked)),
                    "Invalid return chain");
            series.push_back({{"date", date},
                              {"nav", nav},
                              {"reported_nav", end},
                              {"flow", d.flow},
                              {"accrual", accrual},
                              {"reported_return", twr},
                              {"computed_return", step},
                              {"return_index", 100 * reported},
                              {"computed_index", 100 * linked}});
            last_report = end;
            last_nav = nav;
        };
        auto p = portfolio(data, calendar.rbegin()->first, true, observe);
        require(series.size() == calendar.size() && p.at("complete") == true,
                "Incomplete Flex daily ledger");
        close_enough(p.at("net_external_flows").get<long double>() - net, "Ledger flow mismatch");
        json summary = {{"from", calendar.begin()->first},
                        {"to", calendar.rbegin()->first},
                        {"days", series.size()},
                        {"trades", data.at("trades").size()},
                        {"sales", sales},
                        {"conversions", fx_count},
                        {"cash_transactions", transaction_count},
                        {"currencies", currencies.size()},
                        {"commission_currency_adjustments", fee_adjustments},
                        {"specific_lot_sales", specific_lots},
                        {"cash_checks", n_cash},
                        {"position_checks", n_pos},
                        {"fifo_differences", n_fifo},
                        {"open_fifo_differences", final_fifo},
                        {"positions", latest.size()},
                        {"max_cash_error", max_cash},
                        {"max_basis_error", max_cost},
                        {"max_average_error", max_avg},
                        {"max_fifo_difference", max_fifo},
                        {"max_nav_error", max_nav},
                        {"max_return_error_bp", max_twr * 10000},
                        {"broker_twr", reported - 1},
                        {"computed_twr", linked - 1},
                        {"net_flow", net},
                        {"broker_nav", last_report},
                        {"computed_nav", last_nav},
                        {"profit", last_report - net},
                        {"worst_day", worst_date},
                        {"worst_return", worst}};
        return {{"summary", std::move(summary)},
                {"daily", std::move(series)},
                {"positions", std::move(latest)}};
    }
};
} // namespace
json flex_history(const json &documents, const std::string &mode) {
    require(documents.is_array() && !documents.empty() && documents.size() <= 32,
            "Select 1–32 Flex XML documents");
    History h;
    std::vector<decltype(flex_xml(""))> xml;
    for (const auto &s : documents) {
        require(s.is_string(), "Expected Flex XML text");
        xml.push_back(flex_xml(s.get_ref<const std::string &>()));
        h.read(xmlDocGetRootElement(xml.back().get()), mode);
    }
    h.normalize();
    h.data = merge_data(empty_data(), h.data);
    auto report = h.audit();
    auto last = h.calendar.rbegin()->first;
    h.emit("raw_sources", {{"id", "flex-history-" + h.account + "-" + last},
                           {"date", last},
                           {"document", std::move(report)}});
    return std::move(h.data);
}
} // namespace reach
