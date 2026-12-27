#pragma once
#include "strategy.hpp"
#include <array>

namespace reach {
using FactorRow = std::array<double, 7>;
struct DriverData {
    std::map<std::string, ReferencePrices> prices;
    std::map<std::string, FactorRow> factors;
    std::string price_issue, factor_issue, price_vintage, factor_vintage;
};
const std::map<std::string, std::string> &industry_indices();
DriverData driver_cache(const std::string &mode, const std::string &root,
                        const std::string &through);
struct DriverOptions {
    std::string period = "ALL";
    int equity_pct = 100;
    json shock = json::object();
};
DriverOptions driver_options(const json &options);
json drivers_analysis(const json &ledger, const json &receipt, const json &analysis,
                      const StrategyProfile &profile, const DriverData &data,
                      const Reference &total, const DriverOptions &options);
namespace drivers {
using Real = long double;
struct Observation {
    std::string date;
    Real r;
    FactorRow factors;
};
json regression(const std::vector<Observation> &rows);
json factor_view(const json &daily, const DriverData &data);
json stress_view(const json &positions, Real nav, Real accrual, const json &shock,
                 const json &market_drop);
} // namespace drivers
} // namespace reach
