#pragma once
#include "core.hpp"
namespace reach {
using ReferencePrices = std::map<std::string, double>;
struct Reference {
    std::string id, fetched, issue;
    ReferencePrices points;
};
struct RiskSettings {
    std::string benchmark = "NASDAQNQGIT";
    std::string rate = "DGS3MO";
    int flow_pct = 20;
};
RiskSettings risk_settings(std::string benchmark, std::string rate, const std::string &flow_pct);
json flex_risk(const json &analysis, const Reference &index, const Reference &rates, int flow_pct);
} // namespace reach
