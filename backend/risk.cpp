#include "risk.hpp"
#include <optional>

namespace reach {
RiskSettings risk_settings(std::string benchmark, std::string rate, const std::string &flow_pct) {
    require(benchmark == "NASDAQNQGIT" || benchmark == "SP500", "Unsupported benchmark");
    require(rate == "ZERO" || rate == "DGS3MO", "Unsupported risk-free series");
    require(std::regex_match(flow_pct, std::regex("[1-9][0-9]?|100")),
            "Expected flow percentage 1-100");
    return {benchmark, rate, std::stoi(flow_pct)};
}
namespace {
using Real = long double;
using Rate = std::optional<Real>;
constexpr Real annual = 252;
constexpr Real eps = 1.e-14L;
json optional(Rate v) {
    return v ? json(*v) : json(nullptr);
}
Real number_at(const json &row, const char *name) {
    auto x = row.at(name).get<Real>();
    require(row.at(name).is_number() && std::isfinite(x), "Invalid risk input");
    return x;
}
struct Step {
    std::string day;
    Real r, opening, flow, pnl, fees;
    Rate hurdle;
    Real base() const {
        return opening + flow;
    }
    bool large(int pct) const {
        return opening > 0 && std::abs(flow) * 100 >= opening * pct;
    }
};
struct Moments {
    size_t count = 0;
    Real mean = 0, m2 = 0, downside = 0;
    void push(Real x) {
        ++count;
        Real delta = x - mean;
        mean += delta / count;
        m2 += delta * (x - mean);
        if (x < 0)
            downside += x * x;
    }
    Real sd() const {
        return count > 1 ? std::sqrt(std::max(0.L, m2) / (count - 1)) : 0;
    }
    Real lower() const {
        return count ? std::sqrt(downside / count) : 0;
    }
    json ratio(Real deviation) const {
        return count >= 2 && deviation > eps ? json(mean * std::sqrt(annual) / deviation)
                                             : json(nullptr);
    }
};
// Start at one, even when the first day loses money. Keep recovery of the
// deepest episode independent of the current drawdown and of subsequent peaks.
struct Path {
    Moments raw, excess;
    Real growth = 1, peak = 1, worst = 0, current = 0, rf = 1;
    std::string peak_day, from, trough, recovered, worst_day;
    Real worst_return = std::numeric_limits<Real>::max();
    explicit Path(const std::string &anchor) : peak_day(anchor) {}
    void step(const std::string &day, Real r, Rate hurdle) {
        require(std::isfinite(r) && r >= -1, "Invalid return");
        raw.push(r);
        if (hurdle) {
            excess.push(r - *hurdle);
            rf *= 1 + *hurdle;
        }
        growth *= 1 + r;
        require(std::isfinite(static_cast<double>(growth * 100)), "Unrepresentable risk path");
        if (growth >= peak * (1 - eps)) {
            if (worst < 0 && recovered.empty())
                recovered = day;
            peak = std::max(growth, peak);
            peak_day = day;
        }
        current = growth / peak - 1;
        if (std::abs(current) < eps)
            current = 0;
        if (current < worst - eps) {
            worst = current;
            from = peak_day;
            trough = day;
            recovered.clear();
        }
        if (r < worst_return) {
            worst_return = r;
            worst_day = day;
        }
    }
    json summary() const {
        bool complete = excess.count == raw.count && raw.count >= 2;
        auto deviation = worst_return - raw.mean;
        return {{"count", raw.count},
                {"worst_variance_share",
                 raw.sd() > eps ? json(deviation * deviation / raw.m2) : json(nullptr)},
                {"twr", growth - 1},
                {"max_drawdown", worst},
                {"current_drawdown", current},
                {"peak", from.empty() ? json(nullptr) : json(from)},
                {"trough", trough.empty() ? json(nullptr) : json(trough)},
                {"recovery", recovered.empty() ? json(nullptr) : json(recovered)},
                {"worst_date", worst_day},
                {"worst_return", worst_return},
                {"volatility", raw.count >= 2 ? json(raw.sd() * std::sqrt(annual)) : json(nullptr)},
                {"rate_count", excess.count},
                {"hurdle_return", excess.count == raw.count ? json(rf - 1) : json(nullptr)},
                {"downside", complete ? json(excess.lower() * std::sqrt(annual)) : json(nullptr)},
                {"sharpe", complete ? excess.ratio(excess.sd()) : json(nullptr)},
                {"sortino", complete ? excess.ratio(excess.lower()) : json(nullptr)}};
    }
};
json metadata(const Reference &ref, const std::string &until) {
    auto it = ref.points.upper_bound(until);
    return {{"id", ref.id},
            {"fetched", ref.fetched},
            {"issue", ref.issue},
            {"through", it == ref.points.begin() ? json(nullptr) : json(std::prev(it)->first)}};
}
// Use only an earlier observation. First funding has no previous closing
// statement, so use one day. Avoid replacing a stale yield by zero.
Rate hurdle(const Reference &rates, const std::string &previous, const std::string &day) {
    if (rates.id == "ZERO")
        return 0;
    auto it = previous.empty() ? rates.points.lower_bound(day) : rates.points.upper_bound(previous);
    if (it == rates.points.begin())
        return {};
    --it;
    if (days(it->first, day) > 7)
        return {};
    int elapsed = previous.empty() ? 1 : days(previous, day);
    return it->second / 100.L * elapsed / 365.L;
}

using Iter = std::vector<Step>::const_iterator;
json comparison(Iter begin, Iter end, const std::string &anchor, const Reference &index) {
    json out = {{"issue", index.issue}, {"curve", json::array()}};
    if (!index.issue.empty())
        return out;
    // A close on the opening boundary belongs to both series, never to just one.
    // Compound every Flex day until the next exact common close. No filled index prices.
    bool anchored = anchor < begin->day && index.points.contains(anchor);
    auto first = begin;
    if (!anchored) {
        while (first != end && !index.points.contains(first->day))
            ++first;
        if (first == end) {
            out["issue"] = "no_common_close";
            return out;
        }
    }
    std::string left = anchored ? anchor : first->day, last = left;
    if (!anchored)
        ++first;
    Path fund(left), market(left);
    auto &curve = out.at("curve");
    Real price = index.points.at(left), gross = 1, rf = 1, covariance = 0;
    bool complete = true;
    Moments active;
    size_t covered = 0, combined = 0;
    bool gap = false;
    curve.push_back({{"date", left},
                     {"portfolio", 100},
                     {"benchmark", 100},
                     {"portfolio_dd", 0},
                     {"benchmark_dd", 0}});
    for (auto it = first; it != end; ++it) {
        gross *= 1 + it->r;
        if (it->hurdle)
            rf *= 1 + *it->hurdle;
        else
            complete = false;
        auto found = index.points.find(it->day);
        if (found == index.points.end())
            continue;
        gap = gap || days(last, it->day) > 7;
        Real a = gross - 1, b = found->second / price - 1;
        Rate h = complete ? Rate(rf - 1) : Rate();
        Real old = fund.raw.mean;
        fund.step(it->day, a, h);
        market.step(it->day, b, h);
        active.push(a - b);
        covariance += (a - old) * (b - market.raw.mean);
        price = found->second;
        last = it->day;
        covered = static_cast<size_t>(it - first) + 1;
        combined = covered - active.count;
        curve.push_back({{"date", last},
                         {"portfolio", fund.growth * 100},
                         {"benchmark", market.growth * 100},
                         {"portfolio_dd", fund.current},
                         {"benchmark_dd", market.current}});
        gross = rf = 1;
        complete = true;
    }
    if (!active.count || gap) {
        out["issue"] = gap ? "market_gap" : "insufficient_overlap";
        curve.clear();
        return out;
    }
    auto &x = fund.raw, &y = market.raw;
    bool vary = x.sd() > eps && y.sd() > eps;
    out.update(
        {{"start", left},
         {"end", last},
         {"count", active.count},
         {"combined_days", combined},
         {"excluded_start", first - begin},
         {"excluded_end", end - first - static_cast<ptrdiff_t>(covered)},
         {"portfolio", fund.summary()},
         {"market", market.summary()},
         {"difference", fund.growth - market.growth},
         {"relative", fund.growth / market.growth - 1},
         {"beta", y.sd() > eps ? json(covariance / y.m2) : json(nullptr)},
         {"correlation",
          vary ? json(std::clamp(covariance / std::sqrt(x.m2 * y.m2), -1.L, 1.L)) : json(nullptr)},
         {"tracking_error",
          active.count >= 2 ? json(active.sd() * std::sqrt(annual)) : json(nullptr)},
         {"information_ratio", active.ratio(active.sd())}});
    return out;
}
// Preserve each day's observed dollar P&L, deposits and starting equity for
// these local sensitivities. Changing today's base never changes tomorrow's book.
json period(Iter begin, Iter end, const json &p, const Reference &index, int pct) {
    auto anchor = str(p, "anchor");
    Path actual(anchor), before_fees(anchor), late(anchor);
    json events = json::array(), costs = json::array(), curve = json::array();
    Real linked = 0, large_linked = 0, large_fees = 0, paid = 0, late_base_linked = 0;
    int deposits = 0, withdrawals = 0;
    bool valid = true;
    for (auto it = begin; it != end; ++it) {
        auto &d = *it;
        Real weight = actual.growth, cost = -d.fees / d.base();
        bool large = d.large(pct);
        Rate ratio, late_r;
        if (d.opening > 0) {
            ratio = d.flow / d.opening;
            late_r = d.pnl / d.opening;
        }
        Real contribution = weight * d.r;
        if (large) {
            if (d.flow > 0)
                ++deposits;
            else
                ++withdrawals;
            large_linked += contribution;
            large_fees += weight * cost;
            late_base_linked += weight * (d.r - *late_r);
            if (*late_r < -1)
                valid = false;
        }
        if (d.flow != 0 || d.fees != 0) {
            json event = {{"date", d.day},
                          {"flow", d.flow},
                          {"opening", d.opening},
                          {"base", d.base()},
                          {"large", large},
                          {"flow_ratio", optional(ratio)},
                          {"pnl", d.pnl},
                          {"return", d.r},
                          {"linked", contribution},
                          {"end_flow_return", optional(late_r)},
                          {"base_effect", late_r ? json(d.r - *late_r) : json(nullptr)},
                          {"fees", d.fees},
                          {"fee_return", cost},
                          {"fee_linked", weight * cost}};
            if (d.flow != 0)
                events.push_back(event);
            if (d.fees != 0)
                costs.push_back(event);
        }
        actual.step(d.day, d.r, d.hurdle);
        before_fees.step(d.day, d.r - cost, d.hurdle);
        if (valid)
            late.step(d.day, large ? *late_r : d.r, d.hurdle);
        linked += weight * cost;
        paid += d.fees;
        curve.push_back({{"date", d.day},
                         {"index", actual.growth * 100},
                         {"drawdown", actual.current},
                         {"before_fees", before_fees.growth * 100},
                         {"large", large},
                         {"return", d.r},
                         {"fee_return", cost},
                         {"hurdle", optional(d.hurdle)}});
    }
    for (auto &point : curve) {
        auto diff = number_at(point, "return") - actual.raw.mean;
        point["variance_share"] =
            actual.raw.sd() > eps ? json(diff * diff / actual.raw.m2) : json(nullptr);
    }
    std::stable_sort(costs.begin(), costs.end(),
                     [](auto &a, auto &b) { return a.at("fee_linked") < b.at("fee_linked"); });
    require(std::abs(number_at(p, "twr") - (actual.growth - 1)) < 1e-8L &&
                std::abs(number_at(p.at("costs"), "commissions") - paid) < .005L,
            "Risk and investment totals differ");
    return {{"label", str(p, "label")},
            {"start", begin->day},
            {"end", std::prev(end)->day},
            {"anchor", anchor},
            {"actual", actual.summary()},
            {"curve", std::move(curve)},
            {"comparison", comparison(begin, end, anchor, index)},
            {"flows",
             {{"events", std::move(events)},
              {"large_deposits", deposits},
              {"large_withdrawals", withdrawals},
              {"large_linked", large_linked},
              {"large_fee_linked", large_fees},
              {"base_effect_linked", late_base_linked},
              {"end_flow", valid ? late.summary() : json(nullptr)}}},
            {"costs",
             {{"paid", paid},
              {"events", std::move(costs)},
              {"linked", linked},
              {"before_fees", before_fees.summary()},
              {"sensitivity", before_fees.growth - actual.growth}}}};
}
} // namespace
json flex_risk(const json &analysis, const Reference &index, const Reference &rates, int flow_pct) {
    if (analysis.empty())
        return json::object();
    risk_settings(index.id, rates.id, std::to_string(flow_pct));
    auto through = str(analysis, "through");
    std::vector<Step> series;
    std::map<std::string, size_t> offsets;
    Real opening = 0;
    std::string previous;
    for (const auto &row : analysis.at("daily")) {
        auto day = str(row, "date");
        require(day > previous && day <= through, "Invalid daily date");
        auto &parts = row.at("parts");
        Real fees = -number_at(parts, "stock_commission") - number_at(parts, "fx_commission");
        offsets.emplace(day, series.size());
        auto &d =
            series.emplace_back(day, number_at(row, "return"), opening, number_at(row, "flow"),
                                number_at(row, "pnl"), fees, hurdle(rates, previous, day));
        require(d.base() > 0 && fees >= 0 && std::abs(d.r - d.pnl / d.base()) < .0001L,
                "Invalid daily base or costs");
        opening = number_at(row, "nav");
        require(std::abs(opening - d.base() - d.pnl) < .005L, "Equity bridge mismatch");
        previous = day;
    }
    require(!series.empty() && previous == through, "Empty or incomplete risk series");
    json periods = json::array();
    for (const auto &p : analysis.at("periods")) {
        auto a = offsets.at(str(p, "start")), b = offsets.at(str(p, "end"));
        require(a <= b && b - a + 1 == p.at("observations") &&
                    str(p, "anchor") == series[a ? a - 1 : 0].day,
                "Invalid risk period");
        periods.push_back(period(series.cbegin() + a, series.cbegin() + b + 1, p, index, flow_pct));
    }
    return {{"as_of", analysis.at("as_of")},
            {"through", through},
            {"currency", "USD"},
            {"benchmark", metadata(index, through)},
            {"rate", metadata(rates, through)},
            {"flow_pct", flow_pct},
            {"annual_periods", 252},
            {"periods", std::move(periods)}};
}
} // namespace reach
