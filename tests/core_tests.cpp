#include "../backend/core.hpp"
#include "../backend/ibkr.hpp"
#include "../backend/imports.hpp"
#include "../backend/market.hpp"
#include <functional>
#include <iostream>
using namespace reach;
int checks = 0;
void check(bool ok, const std::string &message) {
    ++checks;
    if (!ok)
        throw std::runtime_error("FAILED: " + message);
}
void near(double a, double b, const std::string &label) {
    check(std::abs(a - b) < 1e-5,
          label + " expected " + std::to_string(b) + " got " + std::to_string(a));
}
void rejects(std::function<void()> f, const std::string &label) {
    bool thrown = false;
    try {
        f();
    } catch (const std::exception &) {
        thrown = true;
    }
    check(thrown, label);
}
json instrument(std::string ccy = "USD") {
    return {{"id", "I"},          {"symbol", "TEST"},     {"name", "Test"},
            {"exchange", "TEST"}, {"country", "US"},      {"sector", "Industrials"},
            {"currency", ccy},    {"asset_class", "STK"}, {"sec_cik", "123"}};
}
json trade(std::string id, std::string date, std::string qty, std::string price,
           std::string fee = "0", std::string ccy = "USD", std::string strategy = "core") {
    return {{"id", id},
            {"account", "A"},
            {"instrument", "I"},
            {"strategy", strategy},
            {"date", date},
            {"quantity", qty},
            {"price", price},
            {"fee", fee},
            {"currency", ccy},
            {"source", "Test"},
            {"source_url", "manual:test"}};
}
json cash(std::string id, std::string date, std::string amount, std::string kind = "deposit",
          std::string ccy = "USD") {
    return {{"id", id},        {"account", "A"},   {"strategy", "core"},
            {"date", date},    {"amount", amount}, {"kind", kind},
            {"currency", ccy}, {"source", "Test"}, {"source_url", "manual:test"}};
}
json quote(std::string date, std::string price, std::string ccy = "USD") {
    return {{"id", "q-" + date}, {"instrument", "I"},
            {"date", date},      {"price", price},
            {"currency", ccy},   {"status", "manual"},
            {"source", "Test"},  {"source_url", "manual:test"}};
}
json rate(std::string date, std::string value) {
    return {{"id", "f-" + date}, {"date", date},     {"currency", "EUR"},          {"base", "USD"},
            {"rate", value},     {"source", "Test"}, {"source_url", "manual:test"}};
}
json setup(json batch, std::string ccy = "USD") {
    batch["instruments"] = json::array({instrument(ccy)});
    return merge_data(empty_data(), batch);
}
int main() {
    try {
        check(decimal("-0.123456") == -123456, "signed precision");
        check(decimal("1.000001") == 1000001, "six decimal exactness");
        rejects([] { decimal("0.0000001"); }, "reject overprecision");
        rejects([] { decimal("1e6"); }, "reject exponential accounting amounts");
        rejects([] { date("2024-02-30"); }, "reject invalid dates");
        auto d = setup({{"trades", json::array({trade("t1", "2024-01-02", "100", "150", "1"),
                                                trade("t2", "2024-02-01", "50", "180", "1"),
                                                trade("t3", "2024-03-01", "-120", "200", "2")})},
                        {"cashflows", json::array({cash("deposit", "2024-01-01", "20000"),
                                                   cash("div", "2024-02-15", "30", "dividend")})},
                        {"quotes", json::array({quote("2024-03-31", "210")})}});
        auto p = portfolio(d, "2024-03-31");
        auto row = p["positions"][0];
        near(row["quantity"], 30, "FIFO remaining qty");
        near(row["cost_local"], 5400.6, "buy fees retained in remaining basis");
        near(row["realized_base"], 5396.6,
             "FIFO realized incl fees (independent corrected oracle)");
        near(row["unrealized_base"], 899.4, "FIFO unrealized");
        near(p["cash_value"], 20026, "cash ledger");
        near(p["economic_pnl"], 6326, "economic P&L excludes deposit");
        check(merge_data(d, {{"trades", json::array({d["trades"][0]})}})["trades"].size() == 3,
              "idempotent import");
        auto collision = d["trades"][0];
        collision["price"] = "999";
        rejects([&] { merge_data(d, {{"trades", json::array({collision})}}); },
                "immutable ID conflict");
        auto e =
            setup({{"trades", json::array({trade("e1", "2024-01-10", "100", "120", "5", "EUR")})},
                   {"quotes", json::array({quote("2024-03-31", "130", "EUR")})},
                   {"fx", json::array({rate("2024-01-05", "1.1"), rate("2024-01-10", "1.1"),
                                       rate("2024-03-31", "1.2")})},
                   {"cashflows", json::array({cash("d", "2024-01-05", "20000")})}},
                  "EUR");
        auto leg1 = cash("fx1", "2024-01-10", "-13205.5", "fx_transfer");
        leg1["transfer_id"] = "X";
        auto leg2 = cash("fx2", "2024-01-10", "12005", "fx_transfer", "EUR");
        leg2["transfer_id"] = "X";
        e = merge_data(e, {{"cashflows", json::array({leg1, leg2})}});
        auto ep = portfolio(e, "2024-03-31");
        near(ep["nav"], 22394.5, "multi-currency NAV");
        near(ep["economic_pnl"], 2394.5, "historical vs current FX");
        near(ep["positions"][0]["price_pnl_base"], 1194, "price attribution at current FX");
        near(ep["positions"][0]["fx_pnl_base"], 1200.5, "FX attribution on historical basis");
        auto badrate = rate("2024-03-31", "1.3");
        badrate["id"] = "other-provider";
        rejects([&] { merge_data(e, {{"fx", json::array({badrate})}}); },
                "ambiguous dated FX rejected");
        auto missing = e;
        missing["fx"] = json::array({rate("2024-03-31", "1.2")});
        auto missingp = portfolio(missing, "2024-03-31");
        check(missingp["nav"].is_null() && missingp["realized_base"].is_null(),
              "missing historical FX suppresses aggregate (review allegation "
              "disproved)");
        rejects([&] { merge_data(empty_data(), {{"cashflows", json::array({leg1})}}); },
                "unpaired FX leg");
        auto scoped = setup(
            {{"trades", json::array({trade("s1", "2024-01-01", "100", "10", "0", "USD", "alpha"),
                                     trade("s2", "2024-01-02", "100", "20", "0", "USD", "beta"),
                                     trade("s3", "2024-01-03", "-100", "25", "0", "USD", "beta")})},
             {"quotes", json::array({quote("2024-01-03", "30")})}});
        auto sp = portfolio(scoped, "2024-01-03");
        for (auto &r : sp["positions"])
            if (r["strategy"] == "beta")
                near(r["realized_local"], 500, "explicit strategy matching");
        auto sell = trade("oversell", "2024-01-04", "-101", "30", "0", "USD", "alpha");
        auto oversold = merge_data(scoped, {{"trades", json::array({sell})}});
        rejects([&] { portfolio(oversold, "2024-01-04"); }, "no cross-strategy sell or short");
        auto split = setup({{"trades", json::array({trade("b", "2024-01-01", "10", "100"),
                                                    trade("s", "2024-01-03", "-5", "60")})},
                            {"splits", json::array({{{"id", "split"},
                                                     {"account", "A"},
                                                     {"instrument", "I"},
                                                     {"date", "2024-01-02"},
                                                     {"ratio", "2"},
                                                     {"source", "Test"},
                                                     {"source_url", "manual:test"}}})},
                            {"quotes", json::array({quote("2024-01-03", "60")})}});
        auto spl = portfolio(split, "2024-01-03");
        near(spl["positions"][0]["quantity"], 15, "split quantity");
        near(spl["positions"][0]["cost_local"], 750, "split leaves aggregate basis");
        near(spl["realized_base"], 50, "split sale realized");
        auto staleSplit =
            merge_data(split, {{"quotes", json::array({quote("2024-01-01", "100")})}});
        auto exDate = portfolio(staleSplit, "2024-01-02", true);
        check(!exDate["complete"].get<bool>() && exDate["nav"].is_null() &&
                  exDate["positions"][0]["market_value_base"].is_null(),
              "pre-split close must not price post-split shares");
        check(exDate["currency_exposure"]["USD"].is_null() &&
                  exDate["sector_exposure"]["Industrials"].is_null() &&
                  exDate["strategies"][0]["market_value_base"].is_null(),
              "unpriced shares do not create zero exposure");
        auto priced =
            merge_data(staleSplit, {{"quotes", json::array({quote("2024-01-02", "50")})}});
        near(portfolio(priced, "2024-01-02")["market_value"], 1000, "fresh split-date close");
        auto fxOnly =
            setup({{"cashflows", json::array({cash("eu", "2024-01-01", "100", "deposit", "EUR")})},
                   {"fx", json::array({rate("2024-01-01", "1.2"), rate("2024-01-02", "1.08")})}});
        auto fxCurve = portfolio(fxOnly, "2024-01-02", true);
        check(fxCurve["curve"].size() == 2, "FX-only dates revalue foreign cash");
        near(fxCurve["curve"].back()["return_index"], 90, "FX-only return");
        near(fxCurve["max_drawdown"], -.1, "FX-only drawdown");
        auto gap = portfolio(fxOnly, "2024-01-10", true);
        check(gap["curve"].back()["date"] == "2024-01-10" && gap["max_drawdown"].is_null(),
              "expired as-of FX breaks performance chain");
        auto zeroLeg = leg1;
        zeroLeg["amount"] = "0";
        rejects([&] { merge_data(empty_data(), {{"cashflows", json::array({zeroLeg, leg2})}}); },
                "zero is not the opposite leg of a currency exchange");
        auto roundtrip =
            setup({{"cashflows", json::array({cash("d", "2024-01-01", "100"),
                                              cash("w", "2024-01-02", "-100", "withdrawal"),
                                              cash("d2", "2024-01-03", "100")})}});
        auto afterZero = portfolio(roundtrip, "2024-01-03", true);
        check(afterZero["curve"].back()["return_index"].is_null() &&
                  afterZero["max_drawdown"].is_null(),
              "cannot carry returns across a zero denominator");
        auto cashonly =
            setup({{"cashflows", json::array({cash("d", "2024-01-01", "10000"),
                                              cash("w", "2024-05-01", "-3000", "withdrawal"),
                                              cash("f", "2024-05-31", "-15", "fee"),
                                              cash("i", "2024-06-30", "4", "interest")})}});
        auto cp = portfolio(cashonly, "2024-06-30", true);
        near(cp["nav"], 6989, "withdrawal cash");
        near(cp["net_external_flows"], 7000, "net contributions");
        near(cp["economic_pnl"], -11, "fees/interest are returns");
        auto curve =
            setup({{"cashflows", json::array({cash("d", "2024-01-01", "100")})},
                   {"trades", json::array({trade("b", "2024-01-01", "1", "100")})},
                   {"quotes", json::array({quote("2024-01-01", "100"), quote("2024-01-02", "90"),
                                           quote("2024-01-03", "80")})}});
        auto cv = portfolio(curve, "2024-01-03", true);
        near(cv["curve"][2]["return_index"], 80,
             "loss days do not break curve (review allegation disproved)");
        near(cv["max_drawdown"], -.2, "flow-adjusted drawdown");
        auto cf = portfolio(cashonly, "2024-06-30", true);
        near(cf["curve"][1]["return_index"], 100, "withdrawal not a loss");
        json a = {
            {"fcff", 100.0},          {"growth", 0.0},  {"wacc", .1}, {"terminal_growth", 0.0},
            {"net_debt", 0.0},        {"shares", 10.0}, {"years", 5}, {"currency", "USD"},
            {"sector", "Industrials"}};
        near(dcf(a)["per_share"], 100, "perpetuity DCF independent closed form");
        auto grid = dcf_grid(a);
        near(grid["rows"][1]["per_share"][1], 100, "grid uses base DCF");
        near(grid["rows"][0]["per_share"][1], 10 / .09, "grid WACC shift");
        auto edge = a;
        edge["wacc"] = 1.;
        check(dcf_grid(edge)["rows"][2]["per_share"][1].is_null(),
              "invalid adjacent WACC leaves base available");
        edge["years"] = 4294967301LL;
        rejects([&] { dcf(edge); }, "reject wrapped projection period");
        auto missingDividend =
            setup({{"cashflows", json::array({cash("e", "2024-01-01", "1", "dividend", "EUR")})},
                   {"fx", json::array({rate("2024-01-02", "1.1")})}});
        auto incomeView = portfolio(missingDividend, "2024-01-02");
        check(!incomeView["complete"].get<bool>() && incomeView["strategies"].size() == 1 &&
                  incomeView["strategies"][0]["income_base"].is_null(),
              "missing dividend FX visible in income-only strategy");
        auto many = setup({{"cashflows", json::array({cash("d", "2020-01-01", "100")})}});
        for (int i = 0; i < 2001; ++i) {
            std::ostringstream d;
            d << std::chrono::year_month_day(date("2020-01-02") + std::chrono::days(i));
            many["cashflows"].push_back(cash("i" + std::to_string(i), d.str(), "1", "interest"));
        }
        auto limited = portfolio(many, "2026-01-01", true);
        check(limited["nav"] == 2101 && limited["curve"].size() == 2003 &&
                  limited["max_drawdown"] == 0 && limited["curve"].back()["nav"] == 2101,
              "large history retains current valuation and full curve");
        auto longRun = limited.at("performance").at("ranges").at(0);
        near(longRun["cumulative"], 20.01, "2001 cash income events linked once");
        near(longRun["annualized"], std::pow(21.01, 365. / 2192.) - 1,
             "ACT/365 uses elapsed calendar days");
        auto decade = setup({{"cashflows", json::array({cash("start", "2015-12-31", "100")})}});
        for (int year = 2016; year <= 2025; ++year)
            decade["cashflows"].push_back(cash("i" + std::to_string(year),
                                               std::to_string(year) + "-12-31", "10", "interest"));
        auto horizon = portfolio(decade, "2025-12-31", true).at("performance");
        auto &ranges = horizon.at("ranges");
        check(ranges.size() == 6 && ranges.at(5).at("label") == "10Y" &&
                  horizon.at("years").size() == 11,
              "full ten year history, rolling and YTD windows");
        for (size_t i = 2; i < ranges.size(); ++i) {
            double base = 200 - 10 * std::stoi(str(ranges.at(i), "label"));
            near(ranges.at(i).at("cumulative"), 200 / base - 1,
                 "rolling window starts at its own close");
        }
        check(anniversary("2024-02-29", -1) == "2023-02-28", "leap anniversary clips to month end");
        std::vector<Observation> isolated{{"2023-12-23", 80, 0, false},
                                          {"2024-01-05", NAN, 0, false},
                                          {"2024-12-31", 100, 0, false},
                                          {"2025-01-02", 110, 0, false}};
        json incomplete = {{"warnings", json::array()}};
        summarize_performance(incomplete, isolated);
        auto &windows = incomplete.at("performance").at("ranges");
        check(windows.at(0)["cumulative"].is_null() &&
                  windows.at(0)["break_date"] == "2024-01-05" && windows.size() == 2 &&
                  windows.at(1)["label"] == "YTD",
              "no gap bridging or stale one year anchor");
        near(windows.at(1)["cumulative"], .1, "an independent post-gap window is still valid");
        auto cashout =
            setup({{"cashflows", json::array({cash("dep", "2024-01-01", "100"),
                                              cash("w", "2024-01-02", "-20", "withdrawal"),
                                              cash("gain", "2024-01-02", "8", "interest")})}});
        auto wc = portfolio(cashout, "2024-01-02", true);
        near(wc["curve"].back()["return_index"], 108, "withdrawal excluded from portfolio return");
        near(wc["curve"].back()["factor"], 1.08,
             "desktop receives flow-adjusted observation factor");
        check(wc["performance"]["ranges"][0]["annualized"].is_null(),
              "short window has no annualized rate");
        auto cross = setup(
            {{"cashflows", json::array({cash("dep", "2023-12-30", "100")})},
             {"trades", json::array({trade("x", "2023-12-30", "1", "100")})},
             {"quotes", json::array({quote("2023-12-30", "100"), quote("2023-12-31", "110"),
                                     quote("2024-01-01", "99"), quote("2024-01-02", "108")})}});
        auto crossP = portfolio(cross, "2024-01-02", true);
        auto crossR = crossP["performance"];
        near(crossR["ranges"][0]["cumulative"], .08, "total return across year boundary");
        near(crossR["years"][1]["cumulative"], 108. / 110 - 1,
             "year uses last close from previous year");
        near(crossR["ranges"][1]["cumulative"], 108. / 110 - 1, "YTD anchor");
        near(crossP["max_drawdown"], -.1, "peak-to-trough drawdown");
        check(crossR["ranges"][0]["peak"] == "2023-12-31" &&
                  crossR["ranges"][0]["trough"] == "2024-01-01",
              "peak and trough dates");
        auto beforeMark = setup({{"cashflows", json::array({cash("d", "2022-01-04", "100")})},
                                 {"trades", json::array({trade("x", "2022-01-04", "1", "100")})},
                                 {"quotes", json::array({quote("2022-01-01", "101")})}});
        auto older = portfolio(beforeMark, "2022-01-10", true);
        check(older["curve"].size() == 2 && older["curve"][0]["nav"] == 101 &&
                  older["performance"]["ranges"][0]["stale_days"] == 1,
              "carry-in quote and stale observation warning");
        for (const auto *ledger : {&cross, &cashout, &priced, &staleSplit, &d, &e, &fxOnly,
                                   &missingDividend, &beforeMark}) {
            auto series = portfolio(*ledger, "2024-04-04", true);
            for (const auto &point : series.at("curve")) {
                auto standalone = portfolio(*ledger, str(point, "date"));
                for (auto key : {"nav", "pnl"}) {
                    const auto &wanted =
                        standalone.at(std::string(key) == "nav" ? "nav" : "economic_pnl");
                    if (wanted.is_null())
                        check(point.at(key).is_null(), "missing day cannot be backfilled");
                    else
                        near(point.at(key), wanted,
                             "incremental replay agrees with independent daily mark");
                }
            }
        }
        auto invalid = a;
        invalid["terminal_growth"] = .1;
        rejects([&] { dcf(invalid); }, "terminal WACC constraint");
        invalid = a;
        invalid["sector"] = "Financials";
        rejects([&] { dcf(invalid); }, "bank DCF excluded");
        invalid = a;
        invalid["fcff"] = 1e308;
        rejects([&] { dcf(invalid); }, "DCF overflow input rejected");
        auto stressed = stress(ep, {{"equity_shock", -.1}, {"fx_shock", -.05}});
        near(stressed["pnl"], -2262, "joint price/FX stress");
        rejects([&] { stress(missingp, {}); }, "incomplete portfolio cannot stress");
        json raw = {{"cik", 123},
                    {"facts",
                     {{"us-gaap",
                       {{"Revenues",
                         {{"units",
                           {{"USD", json::array({{{"start", "2022-01-01"},
                                                  {"end", "2022-12-31"},
                                                  {"filed", "2023-02-15"},
                                                  {"val", 100},
                                                  {"accn", "0000000123-23-000001"},
                                                  {"form", "10-K"}},
                                                 {{"start", "2022-01-01"},
                                                  {"end", "2022-12-31"},
                                                  {"filed", "2023-06-01"},
                                                  {"val", 95},
                                                  {"accn", "0000000123-23-000002"},
                                                  {"form", "10-K/A"}},
                                                 {{"start", "2022-10-01"},
                                                  {"end", "2022-12-31"},
                                                  {"filed", "2023-02-15"},
                                                  {"val", 25},
                                                  {"accn", "0000000123-23-000001"},
                                                  {"form", "10-K"}}})}}}}}}}}}};
        auto sb = sec_import(raw, "I");
        auto fd = setup(sb);
        auto before = fundamentals(fd, "I", "2023-03-01"),
             after = fundamentals(fd, "I", "2023-07-01");
        near(number(dec(before["selected"][0], "value")), 100, "point-in-time original");
        near(number(dec(after["selected"][0], "value")), 95, "restatement after disclosure");
        auto filings = fd["facts"];
        auto make_fact = [&](std::string code, std::string id, std::string unit, std::string kind,
                             std::string start, std::string end, std::string filed,
                             std::string value, int priority = 1) {
            auto f = filings.at(0);
            f["concept"] = code;
            f["id"] = id;
            f["unit"] = unit;
            f["period_kind"] = kind;
            f["period_start"] = start;
            f["period_end"] = end;
            f["filed"] = filed;
            f["value"] = value;
            f["priority"] = priority;
            validate("facts", f);
            filings.push_back(f);
        };
        make_fact("assets", "bs", "USD", "instant", "", "2022-12-31", "2023-02-15", "300");
        make_fact("assets", "bsQ", "USD", "instant", "", "2023-03-31", "2023-04-04", "310");
        make_fact("assets", "currency", "EUR", "instant", "", "2022-12-31", "2023-03-02", "999");
        make_fact("revenue", "same-day", "USD", "annual", "2022-01-01", "2022-12-31", "2023-06-01",
                  "900", 50);
        make_fact("operating_cashflow", "ytd", "USD", "other", "2022-01-01", "2022-09-30",
                  "2022-11-01", "75");
        make_fact("operating_cashflow", "flow", "USD", "annual", "2022-01-01", "2022-12-31",
                  "2023-02-15", "52");
        make_fact("revenue", "q", "USD", "quarter", "2023-01-01", "2023-03-31", "2023-04-04", "29");
        auto original = financial_statements(filings, "USD", "2023-03-01");
        auto statements = financial_statements(filings, "USD", "2023-07-01");
        auto cell = [](const json &sheet, const std::string &key, size_t i = 0) {
            for (const auto &row : sheet)
                if (row.at("concept") == key)
                    return row.at("cells").at(i);
            throw std::runtime_error("missing statement row");
        };
        const auto &fy = statements["annual"]["sheets"], &qtr = statements["quarter"]["sheets"];
        near(number(dec(cell(original.at("annual").at("sheets").at("income"), "revenue"), "value")),
             100, "no amendment leakage");
        auto amended = cell(fy.at("income"), "revenue");
        check(dec(amended, "value") == 95 * scale && amended["form"] == "10-K/A",
              "as-of first, then mapping priority");
        check(cell(fy.at("balance"), "assets")["id"] == "bs" &&
                  cell(qtr.at("balance"), "assets")["id"] == "bsQ",
              "instant at matching date and listing currency only");
        check(cell(fy.at("cashflow"), "operating_cashflow")["id"] == "flow" &&
                  cell(qtr.at("cashflow"), "operating_cashflow").is_null(),
              "YTD cash flow is not a quarter");
        check(statements["instant"]["periods"].size() == 2 &&
                  original["instant"]["periods"].size() == 1,
              "instant-only reporting dates respect cutoff");
        make_fact("revenue", "fyJan", "USD", "annual", "2023-02-01", "2024-01-31", "2024-03-01",
                  "400");
        make_fact("operating_cashflow", "different-start", "USD", "annual", "2023-02-02",
                  "2024-01-31", "2024-03-01", "55");
        auto feb = financial_statements(filings, "USD", "2024-03-01");
        check(feb["annual"]["periods"].size() == 3 &&
                  feb["annual"]["periods"][0]["end"] == "2024-01-31" &&
                  cell(feb["annual"]["sheets"]["income"], "revenue").is_null(),
              "noncalendar year and unmatched starts retained separately");
        check(before["history"].size() == 2, "annual and quarter history separate");
        check(before.at("annual_series").size() == 1 &&
                  before["annual_series"][0]["values"].size() == 1,
              "quarter excluded from cross-year comparison");
        near(number(dec(after["annual_series"][0]["values"][0], "value")), 95,
             "amendment replaces previous annual value");
        auto years = fd;
        auto first = years["facts"][0];
        first["period_start"] = "2021-01-01";
        first["period_end"] = "2021-12-31";
        first["id"] = "previous";
        first["period_kind"] = "annual";
        years["facts"].push_back(first);
        first["unit"] = "EUR";
        first["id"] = "foreign";
        years["facts"].push_back(first);
        auto series = fundamentals(years, "I", "2023-07-01")["annual_series"];
        check(series.size() == 2 && series[1]["unit"] == "USD" && series[1]["values"].size() == 2 &&
                  series[1]["values"][0]["period_end"] == "2021-12-31",
              "yearly facts ordered and units separate");
        first["priority"] = 4294967296LL;
        rejects([&] { validate("facts", first); }, "mapping priority overflow rejected");
        check(fundamentals(fd, "I", "2023-01-01")["selected"].empty(),
              "no future financial leakage");
        auto wrong = sb;
        wrong["instruments"] = json::array({instrument()});
        wrong["instruments"][0]["sec_cik"] = "999";
        rejects([&] { merge_data(empty_data(), wrong); }, "SEC entity binding");
        auto malformed = fd["facts"][0];
        malformed["id"] = "malformed";
        malformed["period_start"] = "2022-10-01";
        rejects([&] { validate("facts", malformed); }, "annual vs quarter duration guard");
        std::string xml =
            R"(<FlexQueryResponse><FlexStatements><FlexStatement accountId="A" toDate="20240331"><Trades><Trade assetCategory="STK" levelOfDetail="EXECUTION" conid="123" symbol="TEST" currency="USD" listingExchange="XNAS" tradeID="1" tradeDate="20240101" dateTime="20240101;100000" quantity="10" buySell="BUY" tradePrice="100" ibCommission="-1" ibCommissionCurrency="USD"/></Trades><CashTransactions><CashTransaction transactionID="2" type="Deposits/Withdrawals" amount="2000" currency="USD" dateTime="20240101;090000"/></CashTransactions><OpenPositions><OpenPosition levelOfDetail="SUMMARY" assetCategory="STK" conid="123" currency="USD" position="10"/></OpenPositions><CashReport><CashReportCurrency currency="USD" endingCash="999"/></CashReport></FlexStatement></FlexStatements></FlexQueryResponse>)";
        auto flex = flex_import(xml);
        rejects([&] { flex_import(xml, "user"); }, "sample XML never reaches real workspace");
        rejects([&] { user_batch("user", flex); }, "sample JSON never reaches real workspace");
        rejects([] { flex_account("test", "U0000000"); }, "non-test account blocked in tests");
        rejects([] { flex_account("user", "DU0000000"); }, "paper user account rejected");
        check(flex["trades"].size() == 1 && flex["cashflows"].size() == 1 &&
                  flex["reconciliations"].size() == 2,
              "Flex supported sections");
        near(number(dec(flex["trades"][0], "fee")), 1, "Flex negative commissions normalized");
        auto flexdata = merge_data(empty_data(), flex);
        auto fp = portfolio(flexdata, "2024-03-31");
        near(fp["cash"][0]["amount"], 999, "Flex cash ledger");
        check(flex_import(xml) == flex_import(xml), "Flex stable repeated conversion");
        rejects(
            [] {
                flex_import("<!DOCTYPE foo [<!ENTITY x SYSTEM "
                            "'file:///etc/passwd'>]><foo>&x;</foo>");
            },
            "XXE prohibited");
        rejects([] { flex_import("<FlexStatement><CorporateAction/></FlexStatement>"); },
                "unsupported corporate action fail-closed");
        check(decimal("5000000000000") == 5000000000000000000LL, "trillion scale fundamentals");
        rejects([] { decimal("9000000000000.000001"); }, "fixed point boundary overflow");
        check(flex_decimal("+10.00000000") == "10", "Flex trailing zero precision");
        auto stale = portfolio(e, "2024-04-09");
        check(stale["nav"].is_null(), "FX forward fill capped at seven days");
        auto negative_capex = fd["facts"][0];
        negative_capex["concept"] = "capex";
        negative_capex["value"] = "-1";
        rejects([&] { validate("facts", negative_capex); }, "canonical capex sign");
        auto duplicate_split = split["splits"][0];
        duplicate_split["id"] = "second-split";
        rejects([&] { merge_data(split, {{"splits", json::array({duplicate_split})}}); },
                "same date duplicate split rejected");
        {
            json av = {{"Meta Data",
                        {{"2. Symbol", "TEST"},
                         {"3. Last Refreshed", "2024-01-02"},
                         {"5. Time Zone", "US/Eastern"}}},
                       {"Time Series (Daily)",
                        {{"2024-01-02",
                          {{"1. open", "10.0000"},
                           {"2. high", "12.0000"},
                           {"3. low", "9.0000"},
                           {"4. close", "11.0000"},
                           {"5. volume", "100"}}}}}};
            auto daily = alpha_daily_import(av, instrument());
            auto legacy = instrument();
            legacy["country"] = "USA";
            check(alpha_daily_import(av, legacy) == daily,
                  "legacy US desktop registrations supported");
            legacy["country"] = "CA";
            rejects([&] { alpha_daily_import(av, legacy); },
                    "USD listings outside US remain excluded");
            check(daily["bars"].size() == 1 && daily["quotes"].size() == 1,
                  "raw daily maps bar and valuation quote");
            check(daily["quotes"][0]["price"] == "11" && daily["quotes"][0]["status"] == "eod",
                  "raw close and EOD label");
            auto md = merge_data(empty_data(), {{"instruments", json::array({instrument()})}});
            md = merge_data(md, daily);
            check(merge_data(md, daily) == md, "daily import idempotent");
            auto unfinished = av;
            unfinished["Time Series (Daily)"][today()] =
                unfinished["Time Series (Daily)"]["2024-01-02"];
            unfinished["Meta Data"]["3. Last Refreshed"] = today();
            check(alpha_daily_import(unfinished, instrument())["bars"].size() == 1,
                  "unfinished current day excluded");
            auto revised = av;
            revised["Time Series (Daily)"]["2024-01-02"]["4. close"] = "10.5";
            rejects([&] { merge_data(md, alpha_daily_import(revised, instrument())); },
                    "provider revision never silently overwrites");
            auto wrong = av;
            wrong["Meta Data"]["2. Symbol"] = "OTHER";
            rejects([&] { alpha_daily_import(wrong, instrument()); },
                    "wrong provider symbol rejected");
            rejects([&] { alpha_daily_import({{"Information", "quota"}}, instrument()); },
                    "quota message not treated as data");
            auto invalid = av;
            invalid["Time Series (Daily)"]["2024-01-02"]["2. high"] = "8";
            rejects([&] { alpha_daily_import(invalid, instrument()); },
                    "invalid provider candle rejected");
            auto adjusted = av;
            adjusted["Time Series (Daily Adjusted)"] = json::object();
            rejects([&] { alpha_daily_import(adjusted, instrument()); },
                    "adjusted series cannot value raw lots");
            rejects([&] { alpha_daily_import(av, instrument("EUR")); },
                    "currency mismatch rejected");
            auto future = av;
            future["Time Series (Daily)"]["2199-01-01"] =
                future["Time Series (Daily)"]["2024-01-02"];
            rejects([&] { alpha_daily_import(future, instrument()); },
                    "future market data rejected");
        }
        {
            check(ibkr_conid(265598) == "265598", "IBKR integer conid normalized");
            rejects([] { ibkr_conid("../orders"); }, "IBKR conid cannot inject paths");
            rejects([] { ibkr_settings({{"port", 5000}, {"api_key", "secret"}}); },
                    "Gateway rejects API key config");
            rejects([] { ibkr_settings({{"port", 5000}, {"url", "https://external.test"}}); },
                    "Gateway cannot target external hosts");
            rejects([] { ibkr_settings({{"port", 80}}); }, "Gateway privileged ports rejected");
            rejects([] { ibkr_settings({{"port", 4294972296LL}}); }, "Gateway port cannot wrap");
            rejects(
                [] { ibkr_settings({{"port", 5000}, {"ca_pem", "-----BEGIN PRIVATE KEY-----"}}); },
                "Private keys rejected");
            auto rows = ibkr_search_rows(
                json::array({{{"conid", "265598"},
                              {"symbol", "AAPL"},
                              {"accountId", "private"},
                              {"sections", json::array({{{"secType", "STK"}}})}}}));
            check(rows[0]["sections"][0] == "STK" && !rows[0].contains("accountId"),
                  "IBKR search projects public fields only");
            check(ibkr_search_rows(json::array({{{"conid", "-1"}, {"secType", "BOND"}},
                                                {{"conid", "8314"}, {"symbol", "IBM"}}}))
                          .size() == 1,
                  "IBKR bond issuer sentinel does not discard valid contracts");
            auto snap = ibkr_snapshot(json::array({{{"conid", 265598},
                                                    {"31", "C193.18"},
                                                    {"6509", "DpB"},
                                                    {"73", "private position"}}}),
                                      "265598");
            check(snap["availability"] == "延迟" && !snap["pending"].get<bool>(),
                  "IBKR delayed availability preserved");
            check(snap["fields"][0]["value"] == "C193.18" &&
                      snap.dump().find("private position") == std::string::npos,
                  "IBKR prefix retained, position fields excluded");
            check(ibkr_snapshot(json::array({{{"conid", 265598}}}), "265598")["pending"] == true,
                  "IBKR preflight missingness retained");
            check(ibkr_snapshot(json::array({{{"conid", 999}, {"31", "100"}}}),
                                "265598")["pending"] == true,
                  "wrong snapshot conid not consumed");
        }
        {
            json bound = {{"port", 5000}, {"ca_pem", ""}, {"device_id", "device-a"}};
            check(ibkr_bound_settings(bound, "device-a")["port"] == 5000,
                  "IBKR settings accepted on owner device");
            rejects([&] { ibkr_bound_settings(bound, "device-b"); },
                    "IBKR cross-device settings rejected");
            bound.erase("device_id");
            rejects([&] { ibkr_bound_settings(bound, "device-a"); },
                    "unbound legacy IBKR settings not inherited");
        }
        {
            workspace_environment("user", "reachterminal_live");
            workspace_environment("test", "reachterminal_test_unit");
            rejects([] { workspace_environment("test", "reachterminal_live"); },
                    "test runtime cannot open user database");
            rejects([] { workspace_environment("user", "reachterminal_test_unit"); },
                    "user runtime cannot open test database");
            rejects([] { workspace_environment("user", "reachterminal_demo_fixture"); },
                    "user runtime cannot open demo database");
            rejects([] { gateway_environment("test", 5000); },
                    "test runtime cannot reach real Gateway");
            rejects([] { gateway_environment("user", 5001); },
                    "user runtime cannot reach mock Gateway");
            rejects([] { gateway_environment("demo", 5000); },
                    "demo runtime cannot reach any Gateway");
            rejects(
                [] { user_batch("user", {{"instruments", json::array({{{"id", "demo:fake"}}})}}); },
                "user workspace rejects synthetic demo batch");
            rejects(
                [] {
                    user_batch(
                        "user",
                        {{"macro_observations",
                          json::array({{{"id", "fixture"}, {"source", "Synthetic test"}}})}});
                },
                "user workspace rejects explicit test sources");
            rejects(
                [] {
                    user_batch("user", {{"quotes",
                                         json::array({{{"id", "fixture"}, {"status", "demo"}}})}});
                },
                "user workspace rejects demo market status");
        }
        std::cout << json({{"ok", true}, {"checks", checks}}).dump() << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
