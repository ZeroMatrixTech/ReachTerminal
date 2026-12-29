#include "../backend/investment.hpp"
#include <iostream>
using namespace reach;
namespace {
int count = 0;
void check(bool valid, const char *why) {
    if (!valid)
        throw std::runtime_error(why);
    ++count;
}
void near(double a, double b, const char *label) {
    check(std::abs(a - b) < 1e-9, label);
}
void rejects(const json &ledger, const json &receipt) {
    try {
        investment_analysis(ledger, receipt, "2024-01-02");
    } catch (const std::exception &) {
        ++count;
        return;
    }
    throw std::runtime_error("incomplete inputs accepted");
}
} // namespace
int main() {
    try {
        const std::string a = "2021-01-01", b = "2022-01-01", c = "2023-01-01";
        near(xirr({{a, -100}, {b, 110}}).at("annualized"), .1, "one year");
        near(xirr({{a, -100}, {b, 80}}).at("annualized"), -.2, "loss");
        near(xirr({{a, -100}, {b, 100}}).at("annualized"), 0, "break even");
        near(xirr({{a, -100}, {b, -100}, {c, 231}}).at("annualized"), .1, "dated deposits");
        near(xirr({{a, -100}, {b, 1}}).at("annualized"), -.99, "large loss");
        near(xirr({{a, -1}, {b, 21}}).at("annualized"), 20, "large return");
        near(xirr({{"2023-07-01", -100}, {"2024-07-01", 120}}).at("annualized"),
             std::pow(1.2, 365. / 366) - 1, "leap year");
        auto multiple = xirr({{a, -100}, {b, 230}, {c, -132}});
        check(multiple.at("issue") == "multiple_roots" && multiple.at("annualized").is_null() &&
                  multiple.at("roots") == 2,
              "multiple IRR");
        check(xirr({{a, -100}, {b, 220}, {c, -121}}).at("issue") == "ill_conditioned",
              "repeated root");
        check(xirr({{a, -100}, {b, 10}, {c, -200}}).at("issue") == "no_root", "no IRR");
        check(xirr({{a, 100}, {b, 20}}).at("issue") == "one_sign", "no capital contribution");
        check(xirr({{a, 1}}).at("issue") == "insufficient_dates", "same-day flows");
        check(xirr({{a, -1}, {"2021-01-02", 1000}}).at("issue") == "out_of_range", "overflow");
        auto triple = xirr({{a, -100}, {b, 360}, {c, -431}, {"2024-01-01", 171.6L}});
        check(triple.at("roots") == 3 && triple.at("annualized").is_null(), "three roots");
        // Synthetic USD base, EUR stock and EUR cash. On day two the stock
        // is fully sold and EUR strengthens. No ending quote for a closed position.
        std::string first = "2023-12-29", last = "2024-01-02";
        auto data = empty_data();
        auto put = [&](const std::string &kind, const std::string &date, json row) {
            row["source"] = "IBKR Flex history";
            row["account"] = "TEST_ATTR";
            row["date"] = date;
            row["currency"] = "EUR";
            data[kind].push_back(row);
        };
        data["instruments"].push_back({{"id", "I"}, {"symbol", "SYN"}, {"currency", "EUR"}});
        put("fx", first, {{"rate", "1.1"}, {"base", "USD"}});
        put("fx", last, {{"rate", "1.2"}, {"base", "USD"}});
        put("cashflows", first, {{"amount", "200"}, {"kind", "deposit"}});
        put("cashflows", last, {{"amount", "4"}, {"kind", "dividend"}});
        put("cashflows", last, {{"amount", "-1"}, {"kind", "tax"}});
        put("cashflows", last,
            {{"amount", "-2"}, {"kind", "fee"}, {"id", "ibkr-cash:TEST_ATTR:f"}});
        put("cashflows", last, {{"amount", "1"}, {"kind", "fee_refund"}});
        put("cashflows", last, {{"amount", "-50"}, {"kind", "withdrawal"}});
        put("trades", first,
            {{"instrument", "I"}, {"quantity", "2"}, {"price", "50"}, {"fee", "1"}});
        put("trades", last,
            {{"instrument", "I"}, {"quantity", "-2"}, {"price", "56"}, {"fee", "2"}});
        put("quotes", first, {{"instrument", "I"}, {"price", "55"}});
        put("reconciliations", first, {{"instrument", "I"}, {"quantity", "2"}});
        put("reconciliations", first, {{"cash", "99"}});
        put("reconciliations", last, {{"cash", "161"}});
        json receipt = {{"source", "IBKR Flex history"}, {"account", "TEST_ATTR"}, {"date", last}};
        receipt["document"]["summary"] = {{"from", first}, {"to", last}, {"days", 2}};
        receipt["document"]["daily"] = json::array({{{"date", first},
                                                     {"reported_nav", 230.9},
                                                     {"flow", 220},
                                                     {"accrual", 1},
                                                     {"reported_return", 230.9 / 220 - 1}},
                                                    {{"date", last},
                                                     {"reported_nav", 193.2},
                                                     {"flow", -60},
                                                     {"accrual", 0},
                                                     {"reported_return", 193.2 / 170.9 - 1}}});
        auto result = investment_analysis(data, receipt, last);
        auto &all = result.at("periods").at(0);
        auto &second = result.at("periods").at(2);
        auto &parts = result.at("daily").at(1).at("parts");
        near(parts.at("stock_price"), 2.4, "closed trade price contribution");
        near(parts.at("stock_fx"), 11, "security FX");
        near(parts.at("cash_fx"), 9.9, "opening cash FX");
        near(parts.at("dividend"), 4.8, "dividend");
        near(parts.at("accrual"), -1, "accrual reversal");
        near(all.at("profit"), 33.2, "income and costs reconcile");
        near(all.at("costs").at("net_fees"), 4.7, "cash fee refund");
        near(all.at("costs").at("withholding"), 1.2, "withholding separate");
        check(all.at("costs").at("size_bands")[2]["count"] == 2 &&
                  all.at("costs").at("at_least_100bps") == 2,
              "group and count FX-translated trades by USD amount");
        check(all.at("costs").at("size_bands")[0]["bps"].is_null(),
              "absent size band has no fee rate");
        near(all.at("assets").at(0).at("net"), 20.9, "closed equity including FX and fees");
        near(all.at("return_gap"), 0, "linked contributions");
        near(second.at("opening"), 230.9, "prior close is period opening");
        near(second.at("payments").at(1).at("amount"), 253.2, "withdrawal and last close combined");
        check(second.at("short_window") && second.at("annualized_twr").is_null(), "short window");
        auto cut = investment_analysis(data, receipt, first);
        check(cut.at("daily").size() == 1 &&
                  cut.at("periods").at(0).at("xirr").at("annualized").is_null(),
              "as-of cutoff");
        auto broken = data;
        broken["fx"].erase(1);
        rejects(broken, receipt);
        broken = data;
        broken["quotes"].clear();
        rejects(broken, receipt);
        broken = data;
        broken["trades"][0]["fee"] = "0";
        rejects(broken, receipt);
        broken = data;
        broken["cashflows"][5]["account"] = "TEST_OTHER";
        rejects(broken, receipt);
        std::cout << count << " investment checks passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
