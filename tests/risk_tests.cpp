#include "../backend/references.hpp"
#include <iostream>
using namespace reach;
namespace {
int count = 0;
void check(bool b, const char *label) {
    if (!b)
        throw std::runtime_error(label);
    ++count;
}
void near(double a, double b, const char *label) {
    check(std::abs(a - b) < 1e-10, label);
}
template <class F> void reject(F fn) {
    try {
        fn();
    } catch (const std::exception &) {
        ++count;
        return;
    }
    throw std::runtime_error("invalid reference or risk input accepted");
}
const std::string a = "2024-01-03", b = "2024-01-04", c = "2024-01-05", d = "2024-01-08",
                  e = "2024-01-09";
Reference index() {
    return {"NASDAQNQGIT", e, "", {{a, 100}, {b, 90}, {c, 99}, {d, 100}, {e, 120}}};
}
Reference zero() {
    return {"ZERO", "", "", {}};
}
struct Data {
    json doc = {{"daily", json::array()}, {"periods", json::array()}};
    double nav = 0, factor = 1, paid = 0;
    void push(const std::string &day, double flow, double r, double fee = 0) {
        double base = nav + flow;
        nav = base * (1 + r);
        factor *= 1 + r;
        paid += fee;
        doc["through"] = doc["as_of"] = day;
        doc.at("daily").push_back({{"date", day},
                                   {"nav", nav},
                                   {"flow", flow},
                                   {"return", r},
                                   {"pnl", base * r},
                                   {"parts", {{"stock_commission", -fee}, {"fx_commission", 0}}}});
    }
    json run(Reference bench = index(), Reference rates = zero(), int pct = 20) {
        auto start = doc.at("daily").at(0).at("date");
        doc["periods"] = json::array({{{"start", start},
                                       {"end", doc.at("through")},
                                       {"anchor", start},
                                       {"observations", doc.at("daily").size()},
                                       {"label", "ALL"},
                                       {"twr", factor - 1},
                                       {"costs", {{"commissions", paid}}}}});
        return flex_risk(doc, bench, rates, pct).at("periods").at(0);
    }
};
} // namespace
int main() {
    try {
        check(risk_settings("SP500", "DGS3MO", "100").flow_pct == 100, "upper limit");
        reject([] { risk_settings("SP500", "DGS3MO", "0"); });
        reject([] { risk_settings("SP500", "ZERO", "20x"); });
        reject([] { risk_settings("SP500", "DGS3MO", "101"); });
        reject([] { risk_settings("other", "ZERO", "20"); });
        reject([] { risk_settings("SP500", "overnight", "20"); });
        auto csv = std::string("observation_date,SP500\r\n");
        auto data = parse_reference(csv + a + ",45.55\r\n" + b + ",.\n" + c + ",\n", "SP500", d);
        check(data.size() == 1 && data.at(a) == 45.55, "no prices for blanks");
        for (std::string bad : {a + ",nan", a + ",-5", a + ",0", a + ",2,3", a + ",1.2e4",
                                a + ",1\n" + a + ",2", c + ",1\n" + b + ",2", e + ",1", a + ","})
            reject([&] { parse_reference(csv + bad, "SP500", d); });
        reject([&] { parse_reference(csv + a + ",1", "DGS3MO", d); });
        check(parse_reference("observation_date,DGS3MO\n" + a + ",-0.1", "DGS3MO", a).at(a) == -.1,
              "negative yield");
        bool fetched = false;
        reject([&] {
            refresh_references("test", "", [&](auto) {
                fetched = true;
                return csv;
            });
        });
        check(!fetched, "test mode never opens network");
        Data simple;
        simple.push(a, 100, 0);
        auto single = simple.run();
        check(single["actual"]["sharpe"].is_null() && single["actual"]["volatility"].is_null() &&
                  single["comparison"]["issue"] == "insufficient_overlap",
              "one point");
        simple.push(b, 0, -.1);
        simple.push(c, 0, .1);
        auto result = simple.run();
        auto actual = result.at("actual"), rel = result.at("comparison");
        near(actual.at("max_drawdown"), -.1, "peak-to-trough");
        check(actual["peak"] == a && actual["trough"] == b && actual["recovery"].is_null(),
              "open episode");
        near(actual.at("worst_variance_share"), .5, "worst day share of centered squares");
        near(result.at("curve")[2]["variance_share"], .5, "positive shock contributes too");
        near(actual["volatility"], .1 * std::sqrt(252), "sample daily volatility");
        near(actual["downside"], .1 * std::sqrt(84), "full set downside");
        near(actual["sharpe"], 0, "flat mean");
        near(rel["difference"], 0, "same common return");
        near(rel["beta"], 1, "beta");
        near(rel["correlation"], 1, "correlation");
        check(rel["information_ratio"].is_null(), "zero tracking error");
        near(rel["portfolio"]["twr"], -.01, "matched returns");
        simple.push(d, 0, .1);
        auto recovered = simple.run()["actual"];
        check(recovered["recovery"] == d, "recovery date");
        near(recovered["sortino"], .5 * std::sqrt(252), "positive sortino");
        near(recovered["sharpe"], .025 / std::sqrt(.0275 / 3) * std::sqrt(252), "positive sharpe");
        simple.push(e, 0, -.3);
        auto second = simple.run()["actual"];
        check(second["peak"] == d && second["trough"] == e && second["recovery"].is_null(),
              "new deep drawdown");
        auto prices = index();
        prices.points.erase(b);
        prices.points.erase(e);
        auto comp = simple.run(prices)["comparison"];
        check(comp["count"] == 2 && comp["combined_days"] == 1 && comp["excluded_start"] == 1 &&
                  comp["excluded_end"] == 1 && comp["end"] == d,
              "holiday compounding and trimmed end");
        near(comp["curve"][1]["portfolio"], 99, "closed-market return kept");
        near(comp["market"]["twr"], 0, "no future close");
        near(comp["portfolio"]["twr"], .089, "same boundary portfolio");
        prices.points.erase(a);
        check(simple.run(prices)["comparison"]["start"] == c, "trim leading dates");
        prices.points.clear();
        auto empty = simple.run(prices);
        check(empty["comparison"]["issue"] == "no_common_close" && empty["actual"]["count"] == 5,
              "no overlap");
        Data flat;
        flat.push(a, 100, .01);
        flat.push(b, 0, .01);
        auto f = flat.run()["actual"];
        check(f["sharpe"].is_null() && f["sortino"].is_null() && f["max_drawdown"] == 0 &&
                  f["peak"].is_null(),
              "no volatility, no downside");
        check(f.at("worst_variance_share").is_null(), "zero sample variance");
        Reference rates{
            "DGS3MO",
            e,
            "",
            {{"2024-01-02", 3.65}, {a, 7.3}, {b, 1.825}, {c, 3.65}, {d, 9.125}, {e, 40}}};
        auto h = simple.run(index(), rates);
        near(h["curve"][0]["hurdle"], .0001, "strictly previous observation");
        near(h["curve"][1]["hurdle"], .0002, "rate resets");
        near(h["curve"][3]["hurdle"], .0003, "ACT/365 weekend");
        near(h["curve"][4]["hurdle"], .00025, "no same-day yield");
        rates.points.erase("2024-01-02");
        auto gap = simple.run(index(), rates);
        check(gap["actual"]["rate_count"] == 4 && gap["actual"]["sharpe"].is_null() &&
                  gap["actual"]["sortino"].is_null() && gap["actual"]["volatility"].is_number() &&
                  gap["comparison"]["portfolio"]["sharpe"].is_number(),
              "rate coverage specific to window");
        Data late;
        late.push(a, 100, 0);
        late.push("2024-01-24", 0, .1);
        prices = index();
        prices.points["2024-01-24"] = 100;
        auto stale = late.run(prices, rates);
        check(stale["comparison"]["issue"] == "market_gap" && stale["curve"][1]["hurdle"].is_null(),
              "stale quotes and yields");
        Data shocks;
        shocks.push(a, 100, 0);
        shocks.push(b, -90, -.5, 2);
        shocks.push(c, 1, .1, .6);
        auto test = shocks.run();
        auto flows = test["flows"], cost = test["costs"];
        check(flows["large_deposits"] == 1 && flows["large_withdrawals"] == 1 &&
                  !flows["events"][0]["large"].get<bool>() &&
                  flows["events"][0]["base_effect"].is_null(),
              "threshold inclusive, initial funding separate");
        near(flows["events"][1]["base_effect"], -.45, "withdrawal amplification");
        near(flows["events"][2]["base_effect"], -.02, "deposit dilution");
        near(flows["end_flow"]["twr"], .95 * 1.12 - 1, "end-of-day sensitivity");
        near(cost["linked"], -.25, "commission performance contribution");
        near(cost["sensitivity"], .7 * 1.2 - .5 * 1.1, "fixed day bases before commission");
        near(flows["large_linked"], -.45, "linked days");
        near(flows["large_fee_linked"], -.25, "large day fee contribution");
        check(shocks.run(index(), zero(), 50)["flows"]["large_deposits"] == 0,
              "adjustable threshold");
        Data firstLoss;
        firstLoss.push(a, 100, -.25);
        firstLoss.push(b, 200, -.6);
        auto bad = firstLoss.run();
        near(bad["actual"]["max_drawdown"], -.7, "opening wealth included");
        check(bad["flows"]["end_flow"].is_null(), "invalid timing sensitivity");
        Data failed;
        failed.push(a, 10, 0);
        failed.push(b, 0, -1);
        near(failed.run()["actual"]["max_drawdown"], -1, "total loss");
        failed.doc["daily"][1]["nav"] = 2;
        reject([&] { failed.run(); });
        std::cout << count << " risk checks passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
