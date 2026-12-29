#include "../backend/investment.hpp"
#include "../backend/strategy.hpp"
#include <iostream>

using namespace reach;
namespace {
int checks = 0;
void check(bool valid, const char *label) {
    if (!valid)
        throw std::runtime_error(label);
    ++checks;
}
void near(double actual, double expected, const char *label) {
    check(std::abs(actual - expected) < 1e-10, label);
}
const json &row(const json &doc, const std::string &key) {
    for (auto &g : doc.at("groups"))
        if (g.at("key") == key)
            return g;
    throw std::runtime_error("Missing group");
}
template <typename F> void reject(F f) {
    try {
        f();
    } catch (const std::exception &) {
        ++checks;
        return;
    }
    throw std::runtime_error("Expected strategy guard");
}
} // namespace
int main() {
    try {
        const std::string a = "2023-12-29", b = "2024-01-02", c = "2024-01-05", d = "2024-01-08",
                          id = "ibkr:888";
        auto ledger = empty_data();
        ledger["instruments"].push_back({{"id", id}, {"currency", "USD"}, {"symbol", "EXAMPLE"}});
        auto put = [&](const std::string &kind, const std::string &day, json r) {
            r["date"] = day;
            r["currency"] = "USD";
            r["account"] = "TEST_RETURN";
            r["source"] = "IBKR Flex history";
            ledger[kind].push_back(r);
        };
        auto execution = [&](const std::string &day, int n, const char *qty, const char *price) {
            put("trades", day,
                {{"instrument", id},
                 {"id", "ibkr:TEST_RETURN:" + std::to_string(n)},
                 {"strategy", "unallocated"},
                 {"quantity", qty},
                 {"price", price},
                 {"fee", "0"},
                 {"sequence", n}});
        };
        auto close = [&](const std::string &day, const char *cash, const char *qty,
                         const char *px) {
            put("reconciliations", day, {{"cash", cash}});
            if (qty) {
                put("reconciliations", day, {{"instrument", id}, {"quantity", qty}});
                put("quotes", day, {{"instrument", id}, {"price", px}});
            }
        };
        put("cashflows", a, {{"id", "deposit"}, {"amount", "100"}, {"kind", "deposit"}});
        execution(a, 1, "2", "20");
        close(a, "60", "2", "20");
        execution(b, 2, "1", "21");
        close(b, "39", "3", "21");
        execution(c, 3, "-2.5", "24");
        close(c, "99", "0.5", "24");
        execution(d, 4, "-0.5", "22");
        put("cashflows", d,
            {{"id", "ibkr-cash:TEST_RETURN:88"}, {"amount", "2"}, {"kind", "dividend"}});
        close(d, "112", nullptr, nullptr);
        json receipt = {{"source", "IBKR Flex history"}, {"account", "TEST_RETURN"}, {"date", d}};
        receipt["document"]["summary"] = {{"from", a}, {"to", d}, {"days", 4}};
        auto record = [&](const std::string &day, double base, double nav, double flow) {
            receipt["document"]["daily"].push_back({{"date", day},
                                                    {"reported_nav", nav},
                                                    {"reported_return", nav / base - 1},
                                                    {"flow", flow},
                                                    {"accrual", 0}});
        };
        record(a, 100, 100, 100);
        record(b, 100, 102, 0);
        record(c, 102, 111, 0);
        record(d, 111, 112, 0);
        StrategyProfile p;
        p.labels = {{id, "default"}, {"buy:1", "first"}};
        p.cash["88"] = {{"amount", "2"}, {"ex", b},          {"known", d},
                        {"date", d},     {"instrument", id}, {"currency", "USD"}};
        auto run = [&](std::string dim, std::string period = "ALL",
                       std::string end = "2024-01-08") {
            auto doc = investment_analysis(ledger, receipt, end);
            auto risk = flex_risk(doc, {"SP500", "", "not_cached", {}}, {"ZERO", "", "", {}}, 20);
            return strategy_analysis(ledger, receipt, doc, risk,
                                     strategy_options(dim, period, "20"), p);
        };
        auto one = run("strategy", "ALL", a);
        check(one.at("sales").empty() && one.at("purchases").size() == 1 &&
                  one.at("risk_sum").is_null() && one.at("influential").is_null() &&
                  one.at("matrix")[0][0].at("r").is_null(),
              "first mark has no risk estimate");
        auto full = run("strategy");
        near(row(full, "tag:first").at("profit"), 10,
             "ex-date holders receive dividend even after exit");
        near(row(full, "tag:first").at("price_return"), .2,
             "compound stock returns apart from dividends");
        near(row(full, "tag:default").at("profit"), 2, "partial lot remaining after FIFO split");
        check(full.at("sales").size() == 3 && full.at("sales")[1].at("quantity") == .5 &&
                  full.at("unassigned") == 0,
              "fractional exits");
        check(full.at("matrix")[0][1].at("n") == 2 &&
                  full.at("contribution_matrix")[0][1].at("n") == 4,
              "common exposures");
        auto year = run("holding", "2024");
        near(row(year, "age:0–6 天").at("profit"), 6,
             "year anchor, aged entitlements and remaining batch");
        near(row(year, "age:7–29 天").at("profit"), 6, "aging moves only daily changes");
        near(year.at("risk_sum"), 1, "sum of risk shares");
        near(year.at("twr"), .12, "new year carries prior holdings");
        near(row(run("industry"), "industry:未知").at("profit"), 12,
             "unknown industry still has full contributions");
        p.cash["88"]["amount"] = "3";
        reject([&] { run("strategy"); });
        p.cash.clear();
        near(row(run("strategy"), "account").at("profit"), 2,
             "unknown entitlement stays with account");
        p.instruments[id] = {{"symbol", "WRONG"}};
        reject([&] { run("country"); });
        reject([] { strategy_options("strategy", "ALL", "0"); });
        reject([] { strategy_options("anything", "ALL", "20"); });
        std::cout << checks << " strategy checks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
