#pragma once
#include "core.hpp"
namespace reach::flex_days {
using Real = long double;
using Values = std::map<std::string, Real>;
using Rows = std::vector<const json *>;
constexpr Real tolerance = 0.005L;
inline Real local(const json &row, const char *field) {
    return static_cast<Real>(dec(row, field)) / scale;
}
inline Real read(const json &row, const char *field) {
    auto v = row.at(field).get<Real>();
    require(row.at(field).is_number() && std::isfinite(v), "Invalid statement value");
    return v;
}
struct Day {
    std::string date;
    Real nav = 0, flow = 0, accrual = 0, twr = 0;
    Values rates{{"USD", 1}}, cash, stock;
    std::map<std::string, Money> shares, marks;
    Rows trades, flows;
    Real rate(const std::string &c) const {
        auto it = rates.find(c);
        require(it != rates.end() && it->second > 0, "Missing exact daily Flex FX rate");
        return it->second;
    }
};
inline void index_ledger(std::map<std::string, Day> &days, const json &ledger,
                         const std::string &owner, const std::string &until) {
    for (std::string k : {"quotes", "fx", "cashflows", "trades", "reconciliations"})
        for (const auto &row : ledger.at(k)) {
            if (row.value("account", "") != owner ||
                row.value("source", "") != "IBKR Flex history" || str(row, "date") > until)
                continue;
            auto it = days.find(str(row, "date"));
            require(it != days.end(), "Flex activity outside statement calendar");
            auto &d = it->second;
            auto c = str(row, "currency");
            if (k == "cashflows")
                d.flows.push_back(&row);
            else if (k == "fx") {
                require(str(row, "base") == "USD" && d.rates.emplace(c, local(row, "rate")).second,
                        "Duplicate or invalid Flex FX");
            } else if (k == "trades")
                d.trades.push_back(&row);
            else if (k == "quotes") {
                auto px = dec(row, "price");
                require(px > 0 && d.marks.emplace(str(row, "instrument"), px).second,
                        "Invalid daily Flex close");
            } else if (row.contains("cash"))
                require(d.cash.emplace(c, local(row, "cash")).second,
                        "Duplicate Flex cash balance");
            else
                require(d.shares.emplace(str(row, "instrument"), dec(row, "quantity")).second,
                        "Duplicate Flex quantity");
        }
}
} // namespace reach::flex_days
