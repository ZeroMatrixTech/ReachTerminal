#pragma once
// Included by core.hpp after the ledger's date and fixed-point helpers.
namespace reach {
struct Observation {
    std::string day;
    double nav;
    double flow;
    bool stale;
};
inline double return_factor(const Observation &prev, const Observation &p) {
    if (prev.nav <= 0)
        return NAN;
    return (p.nav - (p.flow - prev.flow)) / prev.nav;
}

inline std::string anniversary(const std::string &day, int offset) {
    auto d = std::chrono::year_month_day(date(day)) + std::chrono::years(offset);
    if (!d.ok())
        d = std::chrono::year_month_day(d.year() / d.month() / std::chrono::last);
    std::ostringstream s;
    s << d;
    return s.str();
}

// Each range starts at a closing value. Flows on that first day are already in the base.
inline json performance_range(const std::vector<Observation> &points, size_t first, size_t last,
                              const std::string &label, json *curve = nullptr) {
    const auto &begin = points[first], &end = points[last];
    json out = {{"label", label},          {"start", begin.day},
                {"end", end.day},          {"observations", last - first + 1},
                {"cumulative", nullptr},   {"annualized", nullptr},
                {"max_drawdown", nullptr}, {"peak", nullptr},
                {"trough", nullptr},       {"break_date", nullptr},
                {"net_flow", nullptr},     {"profit", nullptr},
                {"stale_days", 0},         {"issue", nullptr}};
    double factor = 1, peak = 1, dd = 0;
    std::string high = begin.day;
    bool valid = true;
    size_t stale = 0;
    for (size_t i = first; i <= last; ++i) {
        const auto &p = points[i];
        stale += p.stale;
        auto stop = [&](const char *why) {
            if (valid) {
                out["break_date"] = p.day;
                out["issue"] = why;
            }
            valid = false;
        };
        if (!std::isfinite(p.nav) || !std::isfinite(p.flow))
            stop("missing_valuation");
        if (valid && i == first && p.nav <= 0)
            stop("nonpositive_base");
        if (valid && i > first) {
            const auto &prev = points[i - 1];
            if (prev.nav <= 0)
                stop("nonpositive_base");
            else {
                double step = return_factor(prev, p);
                if (step < 0 || !std::isfinite(100 * factor * step))
                    stop("invalid_factor");
                else
                    factor *= step;
            }
        }
        if (valid) {
            if (factor > peak) {
                peak = factor;
                high = p.day;
            }
            if (factor / peak - 1 < dd) {
                dd = factor / peak - 1;
                out["peak"] = high;
                out["trough"] = p.day;
            }
        }
        if (curve) {
            auto &pt = curve->at(i);
            if (valid) {
                pt["return_index"] = factor * 100;
                pt["drawdown"] = factor / peak - 1;
            }
        }
    }
    out["stale_days"] = stale;
    if (std::isfinite(end.flow) && std::isfinite(begin.flow)) {
        double flow = end.flow - begin.flow;
        out["net_flow"] = flow;
        if (std::isfinite(end.nav) && std::isfinite(begin.nav))
            out["profit"] = end.nav - begin.nav - flow;
    }
    if (valid) {
        out["max_drawdown"] = dd;
        if (last > first) {
            out["cumulative"] = factor - 1;
            if (end.day >= anniversary(begin.day, 1)) {
                double annual = std::pow(factor, 365. / days(begin.day, end.day)) - 1;
                if (std::isfinite(annual))
                    out["annualized"] = annual;
            }
        } else
            out["issue"] = "single_point";
    }
    return out;
}

inline void summarize_performance(json &result, const std::vector<Observation> &points) {
    json curve = json::array(), ranges = json::array(), years = json::array();
    result["max_drawdown"] = nullptr;
    result["return_method"] =
        "End-of-day external flows, USD, linked close-to-close observations, ACT/365";
    for (size_t i = 0; i < points.size(); ++i) {
        const auto &p = points[i];
        auto step = i ? return_factor(points[i - 1], p) : NAN;
        curve.push_back(
            {{"date", p.day},
             {"nav", std::isfinite(p.nav) ? json(p.nav) : json(nullptr)},
             {"pnl",
              std::isfinite(p.nav) && std::isfinite(p.flow) ? json(p.nav - p.flow) : json(nullptr)},
             {"return_index", nullptr},
             {"factor", std::isfinite(step) && step >= 0 ? json(step) : json(nullptr)},
             {"drawdown", nullptr},
             {"stale", p.stale}});
    }
    if (!points.empty()) {
        const auto &end = points.back().day;
        size_t first = 0, last = points.size() - 1;
        while (first < last && points[first].nav <= 0)
            ++first;
        auto all = performance_range(points, first, last, "ALL", &curve);
        result["max_drawdown"] = all["max_drawdown"];
        if (!all["break_date"].is_null())
            result["warnings"].push_back("收益指数于 " + str(all, "break_date") +
                                         " 中断，请核对当日估值和上期净值。");
        ranges.push_back(all);
        // Use the nearest available close on or before the cut, within seven days.
        // Report actual boundaries and never substitute a short track record.
        auto anchor = [&](const std::string &cut) {
            auto it =
                std::upper_bound(points.begin(), points.end(), cut,
                                 [](const auto &d, const Observation &p) { return d < p.day; });
            if (it == points.begin() || days((it - 1)->day, cut) > 7)
                return points.size();
            return static_cast<size_t>(it - points.begin() - 1);
        };
        int year = std::stoi(end.substr(0, 4));
        for (int n : {0, 1, 3, 5, 10}) {
            std::string cut = n ? anniversary(end, -n) : std::to_string(year - 1) + "-12-31";
            if (cut < points.front().day)
                continue;
            auto base = anchor(cut);
            if (base < last)
                ranges.push_back(
                    performance_range(points, base, last, n ? std::to_string(n) + "Y" : "YTD"));
        }
        for (size_t i = first; i <= last;) {
            std::string y = points[i].day.substr(0, 4);
            size_t j = i;
            while (j < last && points[j + 1].day.starts_with(y))
                ++j;
            auto previous = std::to_string(std::stoi(y) - 1) + "-12-31";
            auto base = i > first && days(points[i - 1].day, previous) <= 7 ? i - 1 : i;
            auto r = performance_range(points, base, j, y);
            r["partial"] = base == i || (j == last ? points[j].day != y + "-12-31"
                                                   : days(points[j].day, y + "-12-31") > 7);
            years.push_back(std::move(r));
            i = j + 1;
        }
    }
    result["curve"] = std::move(curve);
    result["performance"] = {{"ranges", std::move(ranges)}, {"years", std::move(years)}};
}
} // namespace reach
