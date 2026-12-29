#pragma once
#include "risk.hpp"
namespace reach {
struct StrategyOptions {
    std::string dimension = "strategy", period = "ALL";
    size_t window = 60;
};
StrategyOptions strategy_options(std::string dimension, std::string period, std::string window);
struct StrategyProfile {
    json instruments = json::object(), cash = json::object(), labels = json::object();
    json closes = json::object();
    json historical_fx = json::object();
    std::string vintage;
};
// Daily contributions are passed in memory only to the risk-budget view.
using ContributionSeries = std::map<std::string, std::vector<long double>>;
// Analytics operate only on the already reconciled history, never on a gateway.
json strategy_analysis(const json &ledger, const json &receipt, const json &analysis,
                       const json &risk, const StrategyOptions &options,
                       const StrategyProfile &profile, ContributionSeries *daily = nullptr);
} // namespace reach
