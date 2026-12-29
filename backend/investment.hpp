#pragma once
#include "core.hpp"
namespace reach {
// Investor cash flows: contributions negative, distributions and closing equity positive.
using DatedFlows = std::map<std::string, long double>;
json xirr(const DatedFlows &payments);
json investment_analysis(const json &ledger, const json &receipt, const std::string &as_of);
} // namespace reach
