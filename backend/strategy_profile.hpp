#pragma once
#include "strategy.hpp"

namespace reach {
struct StrategyFiles {
    std::string mode, scope, directory;
    StrategyFiles(const std::string &workspace, const std::string &root, const std::string &owner);
    StrategyProfile load() const;
    std::string revision(const json &labels) const;
    json update(const json &request, const json &ledger, const std::string &owner) const;
};
} // namespace reach
