#pragma once
#include "risk.hpp"
#include <filesystem>
namespace reach {
inline const std::string fred_base = "https://fred.stlouisfed.org/graph/fredgraph.csv?id=";
inline bool fred_endpoint(const std::string &url) {
    return url == fred_base + "NASDAQNQGIT" || url == fred_base + "SP500" ||
           url == fred_base + "DGS3MO";
}
ReferencePrices parse_reference(const std::string &body, const std::string &code,
                                const std::string &vintage);
Reference cached_reference(const std::string &mode, const std::string &root, const std::string &id,
                           const std::string &as_of);
json refresh_references(const std::string &mode, const std::string &root,
                        const std::function<std::string(const std::string &)> &fetch);
} // namespace reach
