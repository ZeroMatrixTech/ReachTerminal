#include "drivers.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace reach {
const std::map<std::string, std::string> &industry_indices() {
    // Broad correspondences only. The classification source and ICB are not identical.
    static const std::map<std::string, std::string> indices{
        {"Information Technology", "NASDAQNQG10"},
        {"Communication Services", "NASDAQNQG15"},
        {"Health Care", "NASDAQNQG20"},
        {"Financials", "NASDAQNQG30"},
        {"Real Estate", "NASDAQNQG35"},
        {"Consumer Discretionary", "NASDAQNQG40"},
        {"Consumer Staples", "NASDAQNQG45"},
        {"Industrials", "NASDAQNQG50"},
        {"Materials", "NASDAQNQG55"},
        {"Energy", "NASDAQNQG60"},
        {"Utilities", "NASDAQNQG65"}};
    return indices;
}
DriverData driver_cache(const std::string &mode, const std::string &root,
                        const std::string &through) {
    namespace fs = std::filesystem;
    require(mode == "user" || mode == "test", "Invalid driver workspace");
    date(through);
    fs::path dir;
    if (mode == "test")
        dir = fs::path(root) / "synthetic-drivers";
    else {
        const char *home = std::getenv("HOME");
        require(home && fs::path(home).is_absolute(), "Missing home directory");
        dir = fs::path(home) / ".local/share/ReachTerminal/drivers";
    }
    DriverData data;
    for (std::string kind : {"prices", "factors"}) {
        auto &issue = kind == "prices" ? data.price_issue : data.factor_issue;
        try {
            auto path = dir / (kind + ".json");
            if (!fs::exists(path)) {
                issue = "not_cached";
                continue;
            }
            require(!fs::is_symlink(dir) && !fs::is_symlink(path) && fs::is_regular_file(path) &&
                        fs::file_size(path) <= 8 * 1024 * 1024,
                    "Invalid driver path");
            std::ifstream in(path);
            auto cache = json::parse(in, nullptr, false);
            require(cache.is_object() && cache.at("version") == 1 && cache.at("type") == kind &&
                        cache.at("mode") == mode,
                    "Mismatched driver cache");
            auto vintage = str(cache, "vintage");
            date(vintage);
            require(mode == "test" || vintage <= today(), "Future vintage");
            auto &series = cache.at("series");
            require(series.is_object() &&
                        series.size() == (kind == "prices" ? industry_indices().size() + 1 : 1),
                    "Incorrect series set");
            auto check = [&](const std::string &s) {
                date(s);
                require(s <= vintage, "Future observation");
            };
            if (kind == "prices") {
                std::vector<std::string> ids{"NASDAQNQGI"};
                for (auto &[_, id] : industry_indices())
                    ids.push_back(id);
                for (auto &id : ids) {
                    auto &points = series.at(id);
                    require(points.is_object(), "Missing column");
                    auto &prices = data.prices[id];
                    for (auto &[day, val] : points.items()) {
                        check(day);
                        require(val.is_number() && val > 0 && val < 1e10, "Invalid index");
                        if (day <= through)
                            prices.emplace(day, val.get<double>());
                    }
                    if (prices.empty())
                        issue = "before_series";
                }
                data.price_vintage = vintage;
            } else {
                auto &points = series.at("developed");
                require(points.is_object(), "Expected factor series");
                for (auto &[day, values] : points.items()) {
                    check(day);
                    require(values.is_array() && values.size() == 7, "Invalid factor columns");
                    for (auto &x : values)
                        require(x.is_number() && x > -1 && x < 1 && x != -0.9999, "Invalid factor");
                    if (day <= through)
                        data.factors.emplace(day, values.get<FactorRow>());
                }
                data.factor_vintage = vintage;
                if (data.factors.empty())
                    issue = "before_series";
            }
        } catch (const std::exception &) {
            issue = "invalid_cache";
            if (kind == "prices")
                data.prices.clear();
            else
                data.factors.clear();
        }
    }
    return data;
}
} // namespace reach
