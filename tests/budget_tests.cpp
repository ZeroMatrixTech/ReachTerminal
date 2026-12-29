#include "../backend/budget.hpp"
#include "../backend/investment.hpp"
#include <iostream>
using namespace reach;
using namespace reach::budget;
namespace {
int count = 0;
void check(bool v, const char *message) {
    if (!v)
        throw std::runtime_error(message);
    ++count;
}
void near(double a, double b, const char *m, double tolerance = 1.e-9) {
    check(std::abs(a - b) < tolerance, m);
}
template <typename F> void reject(F fn) {
    try {
        fn();
    } catch (const std::exception &) {
        ++count;
        return;
    }
    throw std::runtime_error("Expected invalid input to fail");
}
Sample sample(int n) {
    Sample s;
    s.names = {{"x", "X"}, {"y", "Y"}};
    for (int i = 0; i < n; ++i) {
        auto r = i == 0 ? -.3L : i == 1 || i == 2 ? -.15L : .001L;
        s.dates.push_back(std::to_string(1000 + i));
        s.returns.push_back(r);
        s.parts["x"].push_back(r * 1.25L);
        s.parts["y"].push_back(-r * .25L);
    }
    return s;
}
void allocation() {
    auto s = sample(30);
    auto cfg =
        settings({{"targets", {{"x", .75}, {"y", .25}}}, {"limits", {{"var", .10}, {"es", .26}}}});
    auto z = measure(s, 120, cfg);
    near(z["selected"]["var"], .15, "inverse empirical cdf");
    near(z["selected"]["es"], .25, "fractional ES");
    near(z["selected"]["es_usd"], 30, "NAV scaling");
    check(z.at("tail_days").size() == 3, "tie spreading");
    near(z["tail_days"][2]["weight"], 1. / 6, "tie weight");
    near(z["groups"][1]["vol_share"], -.25, "negative diversification");
    near(z["groups"][1]["es_share"], -.25, "negative ES");
    near(z["groups"][0]["vol_gap"], .50, "share vs manual budget");
    check(z["limits"]["var"]["breach"] == true && z["limits"]["es"]["breach"] == false &&
              z["limits"]["volatility"]["breach"] == nullptr,
          "limit semantics");
    check(z.at("levels")[1].at("es").is_null(), "insufficient ES mass");
    auto exact = measure(sample(20), 0, cfg);
    near(exact["selected"]["var"], .15, "integer quantile");
    near(exact["selected"]["es"], .30, "one observation ES");
    check(exact["selected"]["var_usd"].is_null(), "zero equity");
    check(measure(sample(19), 100, cfg)["selected"]["issue"] == "short_tail", "19 insufficient");
    for (size_t i = 0; i < s.returns.size(); ++i) {
        s.returns[i] = .01L;
        s.parts["x"][i] = .02L;
        s.parts["y"][i] = -.01L;
    }
    auto flat = measure(s, 100, cfg);
    check(flat["groups"][0]["vol_share"] == nullptr && flat["groups"][0]["es_share"] == nullptr,
          "zero variance and nonpositive ES");
    near(flat["selected"]["var"], -.01, "preserve signed gains");
    s.parts["x"][0] = .05;
    reject([&] { measure(s, 100, cfg); });
    reject([] { settings({{"targets", {{"x", .7}, {"y", .4}}}}); });
    reject([] { settings({{"window", 30.5}}); });
    reject([] { settings({{"basis", "mix"}}); });
    reject([] { settings({{"confidence_bp", 9990}}); });
    reject([] { settings({{"limits", {{"es", 0}}}}); });
    reject([] { measure(sample(30), 100, settings({{"targets", {{"wrong", 1}}}})); });
}
void walk_forward() {
    // Twelve losses of 10% and one of 5% set the first 95% threshold at 5%.
    // The test day first ties the threshold, then a loss of 20% changes
    // tomorrow's threshold to 10%. The last loss is between 5% and 10%.
    auto ledger = empty_data();
    const std::string id = "ibkr:8888", owner = "TEST_BUDGET";
    ledger["instruments"].push_back({{"id", id}, {"symbol", "FIXTURE"}, {"currency", "USD"}});
    json receipt = {{"source", "IBKR Flex history"}, {"account", owner}};
    std::vector<std::string> dates;
    DriverData data;
    data.factor_issue = "not_cached";
    int prev = 100;
    for (int i = 0; i < 253; ++i) {
        auto ymd = std::chrono::year_month_day(date("2003-01-01") + std::chrono::days(i));
        std::ostringstream s;
        s << int(ymd.year()) << '-' << std::setfill('0') << std::setw(2) << unsigned(ymd.month())
          << '-' << std::setw(2) << unsigned(ymd.day());
        dates.push_back(s.str());
        auto put = [&](const char *table, json row) {
            row.update({{"account", owner},
                        {"source", "IBKR Flex history"},
                        {"date", s.str()},
                        {"currency", "USD"}});
            ledger[table].push_back(row);
        };
        if (!i) {
            put("cashflows", {{"id", "deposit"}, {"kind", "deposit"}, {"amount", "100"}});
            put("trades", {{"id", "ibkr:TEST_BUDGET:1"},
                           {"instrument", id},
                           {"quantity", "1"},
                           {"strategy", "unallocated"},
                           {"price", "100"},
                           {"fee", "0"},
                           {"sequence", 1}});
        }
        int px = i >= 3 && i < 26 && i % 2 ? 90
                 : i == 27 || i == 250     ? 95
                 : i == 251                ? 76
                 : i == 252                ? 70
                                           : 100;
        put("quotes", {{"instrument", id}, {"price", std::to_string(px)}});
        put("reconciliations", {{"cash", "0"}});
        put("reconciliations", {{"instrument", id}, {"quantity", "1"}});
        receipt["document"]["daily"].push_back({{"date", s.str()},
                                                {"reported_nav", px},
                                                {"reported_return", double(px) / prev - 1},
                                                {"flow", i ? 0 : 100},
                                                {"accrual", 0}});
        if (i != 50)
            data.prices["NASDAQNQGI"][s.str()] = px;
        prev = px;
    }
    receipt["date"] = dates.back();
    receipt["document"]["summary"] = {{"from", dates.front()}, {"to", dates.back()}, {"days", 253}};
    auto run = [&](int day) {
        auto analysis = investment_analysis(ledger, receipt, dates[day]);
        return analyze(ledger, receipt, analysis, {}, data, {"NASDAQNQGIT", "", "not_cached", {}},
                       {});
    };
    auto initial = run(249);
    check(initial["history"]["backtest"]["frequency"].is_null(), "no holdout on day 250");
    auto results = run(252);
    auto &bt = results["history"]["backtest"];
    check(bt["observations"] == 3 && bt["exceptions"] == 1,
          "strict exceedance and rolling threshold");
    near(bt["frequency"], 1. / 3, "exclude training days");
    check(bt["events"][0]["date"] == dates[251], "no breach on a tie");
    near(bt["events"][0]["var"], .05, "threshold excludes the test loss");
    near(bt["events"][0]["loss"], .20, "next-day realized loss");
    check(results["snapshot"]["count"] == 250 && results["snapshot"]["omitted"] == 2,
          "missing proxy price excludes both adjacent intervals");
    check(!results["snapshot"].contains("backtest"), "no look-ahead backtest on closing weights");
}
void fits() {
    DriverData data;
    auto rows = json::array();
    for (int i = 0; i < 95; ++i) {
        auto day = std::to_string(1000 + i);
        auto &v = data.factors[day];
        for (int j = 0; j < 6; ++j)
            v[j] = .02 * std::cos(.16 * (j + 1) * i + .7 * j);
        v[6] = .0001;
        double r = v[0] * (i < 50 ? 1.5 : -.75) + v[1] * .45 + v[6];
        rows.push_back(
            {{"date", day}, {"return", r}, {"carry_return", i == 70 ? json(nullptr) : json(r)}});
    }
    data.factors.erase("1045");
    auto fit = rolling(rows, data, 30);
    auto &a = fit.at("account");
    check(a.at("valid") == 36 && fit["stocks"]["valid"] == 16, "break at missing date or exposure");
    near(a["curve"][29]["Mkt-RF"], 1.5, "no look-ahead");
    near(a["curve"][94]["Mkt-RF"], -.75, "regime change");
    check(!a["curve"][74].contains("Mkt-RF") && a["curve"][75]["from"] == "1046",
          "strict consecutive dates");
    check(fit["stocks"]["last"]["to"] == "1044", "stale endpoint explicit");
    data.factor_issue = "not_cached";
    check(rolling(rows, data, 60).at("issue") == "not_cached", "missing reference");
}
void options() {
    json st = {
        {"nav", 1000},
        {"positions", json::array({{{"kind", "stock"},
                                    {"currency", "USD"},
                                    {"spot", 100},
                                    {"symbol", "XYZ"},
                                    {"id", "x"},
                                    {"value", 500}},
                                   {{"kind", "stock"},
                                    {"currency", "CAD"},
                                    {"spot", 80},
                                    {"symbol", "ZYX"},
                                    {"id", "y"},
                                    {"value", 400}},
                                   {{"kind", "cash"}, {"currency", "CAD"}, {"value", -100}},
                                   {{"kind", "cash"}, {"currency", "USD"}, {"value", 200}}})}};
    auto basic = joint_stress(st, json::object());
    near(basic.at("scenarios").back().at("pnl"), -202, "foreign equity cross and debit");
    check(basic.at("scenarios").back().at("margin").is_null(), "no guessed margin");
    json put = {{"underlying", "x"}, {"right", "put"},   {"strike", 100},
                {"contracts", 1},    {"multiplier", 10}, {"days", 365},
                {"volatility", .20}, {"rate", .05},      {"yield", 0}};
    json m = {{"equity_loan", 900},  {"initial", 800},          {"maintenance", 650},
              {"option_initial", 0}, {"option_maintenance", 0}, {"collateral_fraction", 0}};
    json spec = {{"options", json::array({put})}, {"margin", m}, {"shock", {{"days", 365}}}};
    auto view = joint_stress(st, spec);
    auto &sc = view["scenarios"].back();
    auto &leg = sc["legs"].front();
    near(leg.at("mark"), 5.573526022, "put price");
    near(leg.at("delta"), -3.631693488, "scaled delta", 1e-8);
    near(leg.at("gamma"), .18762017346, "scaled gamma");
    near(leg.at("vega_1pp"), 3.752403469, "vega pp", 1e-8);
    near(leg.at("rho_1pp"), -4.18904609, "rho pp", 1e-7);
    near(leg.at("theta_day"), -.04542138, "theta per day", 1e-6);
    check(leg.at("expired") == true && leg.at("delta_after").is_null(), "expiry intrinsic");
    near(sc.at("after"), 1000 - 202 + 200 - 55.73526022, "premium once", 1e-7);
    near(view["scenarios"].front()["after"], 1000, "cash offset");
    near(sc["margin"]["shortfall"], 812.5 - (900 - 202 - 55.73526022), "zero collateral assumption",
         1e-7);
    spec["margin"]["collateral_fraction"] = 1;
    auto credit = joint_stress(st, spec);
    near(credit["scenarios"].back()["margin"]["excess"], 900 - 202 - 55.73526022 + 200 - 812.5,
         "margin shift", 1e-7);
    spec["options"][0]["contracts"] = -1;
    reject([&] { joint_stress(st, spec); });
    spec["margin"]["option_initial"] = 100;
    spec["margin"]["option_maintenance"] = 80;
    spec["margin"]["collateral_fraction"] = 0;
    auto written = joint_stress(st, spec);
    near(written["scenarios"].front()["margin"]["equity_loan"], 900, "short credit offset");
    near(written["scenarios"].back()["margin"]["equity_loan"], 900 - 202 + 55.73526022 - 200,
         "full liability after shock", 1e-7);
    spec["options"].push_back(put);
    spec["margin"]["collateral_fraction"] = .25;
    auto partial = joint_stress(st, spec);
    near(partial["scenarios"].back()["margin"]["recognized_option_value"], -150,
         "haircut applies to long leg only");
    spec["margin"]["collateral_fraction"] = 1;
    auto spread = joint_stress(st, spec);
    near(spread.at("option_delta_usd"), 0, "opposing deltas");
    near(spread.at("scenarios").back().at("option_pnl"), 0, "offsetting legs");
    near(spread["scenarios"].back()["margin"]["maintenance"], 912.5, "explicit add-on");
    spec["shock"]["days"] = 366;
    reject([&] { joint_stress(st, spec); });
    spec["shock"]["days"] = 7;
    spec["options"][1]["underlying"] = "y";
    reject([&] { joint_stress(st, spec); });
    spec["options"][1]["underlying"] = "x";
    spec["options"][1]["spot"] = 12;
    reject([&] { joint_stress(st, spec); });
}
} // namespace
int main() {
    try {
        allocation();
        walk_forward();
        fits();
        options();
        std::cout << count << " budget, tail, rolling factor and option margin checks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
