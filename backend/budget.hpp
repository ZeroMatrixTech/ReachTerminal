#pragma once
#include "drivers.hpp"

namespace reach::budget {
using Real = long double;
using Vector = std::vector<Real>;
struct Sample {
    std::vector<std::string> dates;
    Vector returns;
    ContributionSeries parts;
    std::map<std::string, std::string> names;
};
struct Settings {
    std::string period = "ALL", dimension = "sector", basis = "history";
    int confidence = 9500, window = 60;
    json targets = json::object(), limits = json::object(), joint = json::object();
};
Settings settings(const json &input);
json measure(const Sample &sample, Real nav, const Settings &options);
json rolling(const json &rows, const DriverData &refs, int window);
json joint_stress(const json &stress, const json &input);
json analyze(const json &ledger, const json &receipt, const json &analysis,
             const StrategyProfile &profile, const DriverData &refs, const Reference &index,
             const Settings &options);
} // namespace reach::budget
