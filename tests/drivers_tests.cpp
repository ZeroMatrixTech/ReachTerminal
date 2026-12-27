#include "../backend/drivers.hpp"
#include "../backend/investment.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace reach;
using namespace reach::drivers;
namespace {
int count = 0;
void check(bool pass, const char *text) {
    if (!pass)
        throw std::runtime_error(text);
    ++count;
}
void near(double a, double b, const char *label) {
    check(std::abs(a - b) < 1.e-9, label);
}
template <class F> void reject(F fn) {
    try {
        fn();
    } catch (const std::exception &) {
        ++count;
        return;
    }
    throw std::runtime_error("Missing driver guard");
}
// This temporary home contains generated fixtures only. A matching path
// alone is insufficient to opt a file into either environment.
class Sandbox {
    std::string original;
    bool had_home = false;

  public:
    std::filesystem::path root;
    Sandbox() {
        if (auto home = std::getenv("HOME")) {
            had_home = true;
            original = home;
        }
        char name[] = "/tmp/reach-drivers-XXXXXX";
        auto dir = mkdtemp(name);
        if (!dir)
            throw std::runtime_error("Cannot create isolated cache fixture");
        root = dir;
        if (setenv("HOME", dir, 1) != 0)
            throw std::runtime_error("Cannot isolate cache fixture");
    }
    ~Sandbox() {
        if (had_home)
            setenv("HOME", original.c_str(), 1);
        else
            unsetenv("HOME");
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};
void cache_boundaries() {
    namespace fs = std::filesystem;
    Sandbox fixture;
    auto synthetic = fixture.root / "synthetic-drivers";
    auto home = fixture.root / ".local/share/ReachTerminal/drivers";
    fs::create_directories(synthetic);
    fs::create_directories(home);
    auto write = [](const fs::path &path, const std::string &mode, double rate) {
        json observations = {{"2001-02-01", {rate, 0, 0, 0, 0, 0, 0}},
                             {"2001-02-02", {.02, 0, 0, 0, 0, 0, 0}}};
        json contents = {{"version", 1},
                         {"type", "factors"},
                         {"mode", mode},
                         {"vintage", "2001-02-02"},
                         {"series", {{"developed", observations}}}};
        std::ofstream out(path / "factors.json");
        out << contents.dump();
        if (!out)
            throw std::runtime_error("Cannot write synthetic factor cache");
    };
    auto read = [&](const std::string &mode) {
        return driver_cache(mode, fixture.root.string(), "2001-02-01");
    };
    write(home, "user", .007);
    auto empty = read("test");
    check(empty.factor_issue == "not_cached" && empty.factors.empty(),
          "test cache never falls back to home");
    write(synthetic, "test", .008);
    auto sample = read("test"), local = read("user");
    check(sample.factors.size() == 1 && local.factors.size() == 1, "cut off future reference rows");
    near(sample.factors.at("2001-02-01")[0], .008, "test root only");
    near(local.factors.at("2001-02-01")[0], .007, "home root only");
    write(home, "test", .009);
    write(synthetic, "user", .010);
    for (auto mode : {"test", "user"}) {
        auto wrong = read(mode);
        check(wrong.factor_issue == "invalid_cache" && wrong.factors.empty(),
              "reject misplaced cache");
    }
    fs::create_symlink(home / "factors.json", synthetic / "prices.json");
    check(read("test").price_issue == "invalid_cache", "reject symlinked public cache");
    reject([&] { read("demo"); });
}
} // namespace
int main() {
    try {
        cache_boundaries();
        std::vector<drivers::Observation> rows;
        std::array<double, 7> expected = {.0004, 1.3, -.25, .4, .6, -.2, .12};
        for (int i = 1; i <= 80; ++i) {
            drivers::Observation row{"2026-01-01", expected[0] + .0001, {}};
            row.factors[6] = .0001;
            for (int j = 0; j < 6; ++j) {
                row.factors[j] = .02 * std::sin((j + 2) * .24 * i + j * .4);
                row.r += row.factors[j] * expected[j + 1];
            }
            rows.push_back(row);
        }
        auto fit = regression(rows);
        near(fit.at("r2"), 1, "known full-rank model");
        for (size_t j = 0; j < 7; ++j)
            near(fit.at("coefficients")[j].at("beta"), expected[j], "known factor loading");
        for (auto &r : rows)
            r.factors[3] = r.factors[1];
        check(regression(rows).at("issue") == "rank_deficient", "no rank-deficient estimates");
        for (auto &r : rows)
            r.r = .0001L;
        check(regression(rows).at("issue") == "flat_response", "flat response unavailable");
        rows.resize(29);
        check(regression(rows).at("issue") == "short_sample", "sample minimum");

        json pos = json::array({{{"id", "s"},
                                 {"sector", "Example"},
                                 {"kind", "stock"},
                                 {"currency", "EUR"},
                                 {"value", 100}},
                                {{"kind", "cash"}, {"currency", "EUR"}, {"value", -20}},
                                {{"kind", "cash"}, {"currency", "USD"}, {"value", 19}}});
        auto result = stress_view(
            pos, 100, 1, {{"equity", -.5}, {"sectors", {{"Example", -.2}}}, {"fx", -.1}}, nullptr);
        auto &v = result.at("scenarios").back();
        near(v.at("price"), -20, "price override");
        near(v.at("fx"), -8, "foreign debit revaluation");
        near(v.at("cross"), 2, "multiplicative interaction");
        near(v.at("after"), 74, "fixed accrual");
        reject([&] { stress_view(pos, 101, 1, json::object(), nullptr); });
        reject([] { driver_options({{"scenario", {{"fx", -1}}}}); });
        reject([] { driver_options({{"scenario", {{"sectors", {{"X", 2}}}}}}); });
        reject([] { driver_options({{"equity_pct", 100.5}}); });

        auto ledger = empty_data();
        const std::string id = "ibkr:7", owner = "TEST_BF", a = "2025-12-31", b = "2026-01-01",
                          c = "2026-01-02";
        ledger["instruments"].push_back({{"id", id}, {"symbol", "XYZ"}, {"currency", "USD"}});
        auto put = [&](std::string kind, std::string day, json x) {
            x.update({{"date", day},
                      {"currency", "USD"},
                      {"account", owner},
                      {"source", "IBKR Flex history"}});
            ledger[kind].push_back(x);
        };
        put("cashflows", a, {{"kind", "deposit"}, {"amount", "100"}});
        put("trades", a,
            {{"id", "ibkr:TEST_BF:1"},
             {"instrument", id},
             {"quantity", "5"},
             {"price", "10"},
             {"fee", "0"}});
        put("trades", c,
            {{"id", "ibkr:TEST_BF:2"},
             {"instrument", id},
             {"quantity", "-5"},
             {"price", "13"},
             {"fee", "0"}});
        put("cashflows", c, {{"kind", "withdrawal"}, {"amount", "-100"}});
        for (auto day : {a, b}) {
            put("reconciliations", day, {{"cash", "50"}});
            put("reconciliations", day, {{"instrument", id}, {"quantity", "5"}});
            put("quotes", day, {{"instrument", id}, {"price", day == a ? "10" : "12"}});
        }
        put("reconciliations", c, {{"cash", "15"}});
        json receipt = {{"source", "IBKR Flex history"}, {"account", owner}, {"date", c}};
        receipt["document"]["summary"] = {{"from", a}, {"to", c}, {"days", 3}};
        auto record = [&](std::string day, double nav, double flow, double r) {
            receipt["document"]["daily"].push_back({{"date", day},
                                                    {"reported_nav", nav},
                                                    {"reported_return", r},
                                                    {"flow", flow},
                                                    {"accrual", 0}});
        };
        record(a, 100, 100, 0);
        record(b, 110, 0, .1);
        record(c, 15, -100, .5);
        auto analysis = investment_analysis(ledger, receipt, c);
        DriverData market;
        Reference index{"NASDAQNQGIT", "", "", {{a, 100}, {b, 105}, {c, 105}}};
        market.prices["NASDAQNQGI"] = index.points;
        for (auto &[sector, code] : industry_indices())
            market.prices[code] = {{a, 100},
                                   {b, sector == "Health Care" ? 110. : 100.},
                                   {c, sector == "Health Care" ? 110. : 100.}};
        StrategyProfile p;
        p.instruments[id] = {{"symbol", "XYZ"},
                             {"currency", "USD"},
                             {"sector", "Health Care"},
                             {"first", a},
                             {"trade", "1"}};
        auto run = [&] {
            return drivers_analysis(ledger, receipt, analysis, p, market, index,
                                    driver_options({{"period", "2026"}}));
        };
        check(run()["brinson"]["issue"] == "missing_exit_close",
              "absent exit close not treated as sale price");
        p.closes["2"] = {{"date", c},     {"instrument", id}, {"currency", "USD"},
                         {"price", "13"}, {"quantity", "-5"}, {"close", 14}};
        auto result2 = run();
        auto &model = result2.at("brinson");
        check(model.at("count") == 2 && model.at("anchor") == a,
              "calendar-year opening carried from prior year");
        auto &first = model.at("curve").front();
        near(first.at("effects").at("allocation"), .05 - .1 / 11, "frozen relative allocation");
        near(first.at("effects").at("selection"), .1 / 11, "benchmark-weighted selection");
        near(first.at("effects").at("interaction"), (.5 - 1. / 11) * .1, "interaction");
        near(model.at("curve").back().at("bridge").at("trading"), -.5, "exit slippage to close");
        near(model.at("curve").back().at("bridge").at("flow_base"), 1 - 10. / 110,
             "withdrawal isolated");
        near(model.at("portfolio"), .65, "compound account");
        auto &influence = model.at("sensitivity");
        check(influence.at("excluded") == b, "first observation wins exact tie");
        near(influence.at("portfolio"), .5, "leave out day in portfolio");
        near(influence.at("global"), 0, "leave out same day in benchmark");
        near(influence.at("extras").at("flow_base"), 1 - 10. / 110, "preserve actual weights");
        near(model.at("gap"), 0, "global bridge");
        near(model.at("policy_gap"), 0, "policy bridge");
        near(result2.at("stress").at("scenarios")[0].at("pnl"), 0, "no stocks left");
        p.closes["2"]["quantity"] = "-6";
        reject([&] { run(); });
        p.closes["2"]["quantity"] = "-5";
        p.closes["1"] = {{"date", a},     {"instrument", id}, {"currency", "USD"},
                         {"price", "10"}, {"quantity", "5"},  {"close", 11}};
        // The selected year starts on b. Extend it to include the first trade to check an
        // inconsistent mark.
        reject([&] {
            drivers_analysis(ledger, receipt, analysis, p, market, index,
                             driver_options(json::object()));
        });
        p.closes.erase("1");
        p.instruments.clear();
        auto unknown = run();
        near(unknown["brinson"]["effects"]["selection"], 0,
             "unclassified results never interpreted as selection");
        market.prices["NASDAQNQGI"].erase(b);
        check(run()["brinson"]["issue"] == "no_common_closes", "no filled closes");
        std::cout << count << " factor, attribution and stress checks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
