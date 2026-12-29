#include "drivers.hpp"
#include "flex_days.hpp"
#include <optional>

namespace reach {
namespace {
using namespace flex_days;
using namespace drivers;
constexpr auto global = "NASDAQNQGI";
constexpr auto cash = "cash";
struct Security {
    std::string currency, symbol, sector;
};
using Universe = std::map<std::string, Security>;
struct Segment {
    Real value = 0, price = 0;
};
struct Stamp {
    std::string day, prior;
    Real r = 0, base = 0, nav = 0, opening = 0, pnl = 0, stock = 0, carry = 0, unmarked = 0;
    Values extra;
    std::map<std::string, Segment> segments;
};
Real mark(Money n, Money price) {
    return prorate(product(n, price), 100, scale) / 100.L;
}
Real sum(const Values &items) {
    Real n = 0;
    for (auto &[_, v] : items)
        n += v;
    return n;
}
void add_scaled(Values &result, const Values &items, Real weight) {
    for (auto &[key, v] : items)
        result[key] += weight * v;
}
Universe universe(const json &ledger, const std::map<std::string, Day> &days,
                  const StrategyProfile &profile, const std::string &owner) {
    Universe out;
    std::map<std::string, const json *> stocks;
    for (auto &ins : ledger.at("instruments"))
        stocks[str(ins, "id")] = &ins;
    for (auto &[_, d] : days)
        for (auto *t : d.trades) {
            auto id = str(*t, "instrument");
            if (out.contains(id))
                continue;
            auto &ins = *stocks.at(id);
            Security s{str(ins, "currency"), str(ins, "symbol"), "未知"};
            if (profile.instruments.contains(id)) {
                auto &m = profile.instruments.at(id);
                require(str(m, "symbol") == s.symbol && str(m, "currency") == s.currency &&
                            str(m, "first") == d.date &&
                            std::any_of(d.trades.begin(), d.trades.end(),
                                        [&](auto v) {
                                            return str(*v, "instrument") == id &&
                                                   str(*v, "id") ==
                                                       "ibkr:" + owner + ":" + str(m, "trade");
                                        }),
                        "Driver classification mismatch");
                s.sector = str(m, "sector");
            }
            out[id] = s;
        }
    return out;
}
std::map<std::string, Money> closing_marks(const Day &day, const StrategyProfile &profile,
                                           const std::string &owner) {
    auto prices = day.marks;
    auto prefix = "ibkr:" + owner + ":";
    for (auto t : day.trades) {
        auto id = str(*t, "id");
        require(id.starts_with(prefix), "Unexpected Flex trade identity");
        auto key = id.substr(prefix.size());
        if (!profile.closes.contains(key))
            continue;
        auto &m = profile.closes.at(key);
        auto instrument = str(*t, "instrument");
        auto price = read(m, "close");
        auto same_field = [&](const char *field) {
            return std::abs(std::stold(str(m, field)) - local(*t, field)) < 1.e-7L;
        };
        require(str(m, "instrument") == instrument && str(m, "date") == day.date &&
                    str(m, "currency") == str(*t, "currency") && same_field("quantity") &&
                    same_field("price") && price > 0 && price < 9.e12L,
                "Trade close identity mismatch");
        auto px = static_cast<Money>(std::round(price * scale));
        require(px > 0 && std::abs(price * scale - px) < .0001L, "Invalid close precision");
        auto [it, ok] = prices.emplace(instrument, px);
        require(ok || it->second == px, "Execution and position closes disagree");
    }
    return prices;
}
// Frozen opening quantities make Brinson weights independent of withdrawals.
// Use opening FX for the local-price sleeve. Put its FX cross and all trades
// in explicit bridge rows so the final series is still statement TWR.
Stamp replay(const Day &prev, const Day &day, const json &row, const Universe &u,
             const StrategyProfile &profile, const std::string &owner) {
    Stamp s;
    s.prior = prev.date;
    s.day = day.date;
    s.r = day.twr;
    s.opening = prev.nav;
    s.base = prev.nav + day.flow;
    s.nav = day.nav;
    s.pnl = read(row, "pnl");
    auto &p = row.at("parts");
    auto close = closing_marks(day, profile, owner);
    require(s.base > 0, "Invalid daily attribution base");
    Real cross = 0;
    for (auto &[id, qty] : prev.shares) {
        auto &ins = u.at(id);
        auto rate = prev.rate(ins.currency), local_open = mark(qty, prev.marks.at(id));
        Real v = rate * local_open;
        s.stock += v;
        auto &sector = s.segments[ins.sector];
        sector.value += v;
        if (!close.contains(id)) {
            s.unmarked += v;
            continue;
        }
        auto diff = mark(qty, close.at(id)) - local_open;
        s.carry += diff * rate;
        sector.price += diff * rate;
        cross += diff * (day.rate(ins.currency) - rate);
    }
    auto base = s.base;
    auto &extra = s.extra;
    extra["stock_fx"] = read(p, "stock_fx") / base;
    extra["cash_fx"] = read(p, "cash_fx") / base;
    extra["fx_execution"] = read(p, "fx_execution") / base;
    extra["income"] =
        (read(p, "accrual") + read(p, "dividend") + read(p, "tax") + read(p, "interest")) / base;
    extra["fees"] = (read(p, "stock_commission") + read(p, "fx_commission") + read(p, "other_fee") +
                     read(p, "fee_refund")) /
                    base;
    extra["rounding"] = read(p, "rounding") / base + (day.twr - s.pnl / base);
    extra["price_fx"] = cross / base;
    extra["trading"] = (read(p, "stock_price") - s.carry - cross) / base;
    extra["flow_base"] = s.carry / base - (s.opening > 0 ? s.carry / s.opening : 0);
    require(std::abs(s.r - sum(extra) - (s.opening > 0 ? s.carry / s.opening : 0)) < 1.e-8L,
            "Opening holdings bridge mismatch");
    return s;
}
json positions(const Day &d, const Universe &u) {
    auto out = json::array();
    for (auto &[id, n] : d.shares) {
        const auto &s = u.at(id);
        auto v = mark(n, d.marks.at(id)) * d.rate(s.currency);
        out.push_back({{"id", id},
                       {"symbol", s.symbol},
                       {"sector", s.sector},
                       {"currency", s.currency},
                       {"value", v},
                       {"kind", "stock"},
                       {"spot", static_cast<Real>(d.marks.at(id)) / scale},
                       {"quantity", static_cast<Real>(n) / scale},
                       {"weight", d.nav > 0 ? json(v / d.nav) : json(nullptr)}});
    }
    for (auto &[c, amount] : d.cash)
        if (amount != 0) {
            auto v = amount * d.rate(c);
            out.push_back({{"id", "cash:" + c},
                           {"symbol", c},
                           {"currency", c},
                           {"sector", cash},
                           {"value", v},
                           {"kind", "cash"},
                           {"weight", d.nav > 0 ? json(v / d.nav) : json(nullptr)}});
        }
    return out;
}
struct Interval {
    std::string date;
    Real actual = 0, benchmark = 0, policy = 0, market = 0;
    Values main, extra, weights, policy_weights, replay_shocks;
    std::map<std::string, Values> effects;
};
Interval decompose(const Stamp &s, const DriverData &data, const Reference &total, Real target) {
    Interval interval;
    interval.date = s.day;
    interval.actual = s.r;
    auto change = [&](const ReferencePrices &series) {
        return static_cast<Real>(series.at(s.day)) / series.at(s.prior) - 1;
    };
    auto market = change(data.prices.at(global));
    interval.market = market;
    interval.benchmark = change(total.points);
    Values sector_returns;
    auto &w = interval.weights, &b = interval.policy_weights;
    for (auto &[sector, code] : industry_indices()) {
        sector_returns[sector] = change(data.prices.at(code));
        b[sector] = target / industry_indices().size();
        interval.policy += sector_returns[sector] * b[sector];
    }
    b[cash] = 1 - target;
    auto &main = interval.main;
    main["benchmark_income"] = market - interval.benchmark;
    main["cash_weight"] = (s.stock / s.opening - 1) * market;
    main["sector_tilt"] = main["selection"] = main["unclassified"] = 0;
    for (auto &[name, seg] : s.segments) {
        w[name] = seg.value / s.opening;
        // A broad-index proxy for unclassified stocks and funds. Do not
        // credit their deviation to a sector manager.
        if (!sector_returns.contains(name)) {
            sector_returns[name] = market;
            main["unclassified"] += seg.price / s.opening - w[name] * market;
        }
    }
    w[cash] = 1 - s.stock / s.opening;
    interval.replay_shocks = sector_returns;
    sector_returns[cash] = 0;
    Real explained = 0;
    for (auto &[key, rb] : sector_returns) {
        bool classified = industry_indices().contains(key);
        Real rp = rb;
        if (classified && w[key] > 0) {
            rp = s.segments.at(key).price / s.segments.at(key).value;
            main["sector_tilt"] += w[key] * (rb - market);
            main["selection"] += w[key] * (rp - rb);
        }
        auto &f = interval.effects[key];
        f["allocation"] = (w[key] - b[key]) * (rb - interval.policy);
        f["selection"] = b[key] * (rp - rb);
        f["interaction"] = (w[key] - b[key]) * (rp - rb);
        explained += sum(f);
    }
    interval.extra = s.extra;
    interval.extra["unclassified"] = main.at("unclassified");
    add_scaled(main, s.extra, 1);
    require(std::abs(explained + sum(interval.extra) + interval.policy - s.r) < 1.e-8L &&
                std::abs(sum(main) + interval.benchmark - s.r) < 1.e-8L,
            "Daily Brinson bridge mismatch");
    return interval;
}

// Remove one common observation from both series, keeping every other
// day's realized holdings and flows. This is influence analysis only.
json leave_one_out(const std::vector<Interval> &intervals,
                   std::vector<Stamp>::const_iterator first) {
    if (intervals.size() < 2)
        return nullptr;
    Real mean = 0;
    for (auto &row : intervals)
        mean += row.actual;
    mean /= intervals.size();
    size_t skip = 0;
    for (size_t i = 1; i < intervals.size(); ++i)
        if (std::abs(intervals[i].actual - mean) > std::abs(intervals[skip].actual - mean))
            skip = i;
    if (intervals[skip].actual == mean)
        return nullptr;
    Real growth = 1, all = 1, policy = 1;
    Values bridge, effects, extras;
    // Forward linking avoids division by zero for a total loss.
    auto roll = [](Values &items, Real rate) {
        for (auto &[_, val] : items)
            val *= 1 + rate;
    };
    for (size_t i = 0; i < intervals.size(); ++i) {
        if (i == skip)
            continue;
        auto &row = intervals[i];
        roll(bridge, row.benchmark);
        roll(effects, row.policy);
        roll(extras, row.policy);
        add_scaled(bridge, row.main, growth);
        for (auto &[_, sector] : row.effects)
            add_scaled(effects, sector, growth);
        add_scaled(extras, row.extra, growth);
        growth *= 1 + row.actual;
        all *= 1 + row.benchmark;
        policy *= 1 + row.policy;
    }
    require(std::abs(growth - all - sum(bridge)) < 1.e-8L &&
                std::abs(growth - policy - sum(effects) - sum(extras)) < 1.e-8L,
            "Attribution sensitivity mismatch");
    auto &s = first[skip];
    return {{"excluded", s.day},
            {"day_return", s.r},
            {"net_flow_pct", s.base / s.opening - 1},
            {"portfolio", growth - 1},
            {"global", all - 1},
            {"policy", policy - 1},
            {"global_active", growth - all},
            {"policy_active", growth - policy},
            {"bridge", bridge},
            {"effects", effects},
            {"extras", extras}};
}

// An active effect at t is scaled by portfolio growth before t and
// benchmark growth after t. The difference of the two wealth paths telescopes.
json attribution(const std::vector<Stamp> &stamps, const DriverData &data, const Reference &total,
                 int equity_pct, json &market_drop, const json &pos) {
    json out = {{"issue", ""},
                {"price_vintage", data.price_vintage},
                {"total_vintage", total.fetched},
                {"equity_pct", equity_pct},
                {"total_series", total.id}};
    auto fail = [&](const std::string &reason) {
        out["issue"] = reason;
        return out;
    };
    if (!data.price_issue.empty())
        return fail(data.price_issue);
    if (!total.issue.empty())
        return fail("benchmark_" + total.issue);
    if (total.id != "NASDAQNQGIT" || !data.prices.contains(global))
        return fail("missing_index");
    auto available = [&](const std::string &day) {
        if (!total.points.contains(day) || !data.prices.at(global).contains(day))
            return false;
        for (auto &[_, id] : industry_indices())
            if (!data.prices.contains(id) || !data.prices.at(id).contains(day))
                return false;
        return true;
    };
    auto overlap = [&](const Stamp &s) {
        return !s.prior.empty() && available(s.day) && available(s.prior);
    };
    auto first = std::find_if(stamps.begin(), stamps.end(), overlap);
    if (first == stamps.end())
        return fail("no_common_closes");
    auto end = std::find_if(stamps.rbegin(), stamps.rend(), overlap).base();
    std::vector<Interval> intervals;
    for (auto it = first; it != end; ++it) {
        if (!overlap(*it))
            return fail("index_gap");
        if (it->opening <= 0)
            return fail("no_opening_nav");
        if (it->unmarked > 0)
            return fail("missing_exit_close");
        intervals.push_back(decompose(*it, data, total, equity_pct / 100.L));
    }
    out["anchor"] = first->prior;
    out["start"] = first->day;
    out["end"] = intervals.back().date;
    out["omitted_start"] = first - stamps.begin();
    out["omitted_end"] = stamps.end() - end;
    size_t n = intervals.size();
    out["count"] = n;
    std::vector<Real> suffix(n + 1, 1), policy_suffix(n + 1, 1);
    for (size_t i = n; i-- > 0;) {
        suffix[i] = suffix[i + 1] * (1 + intervals[i].benchmark);
        policy_suffix[i] = policy_suffix[i + 1] * (1 + intervals[i].policy);
    }
    Real growth = 1, market = 1, policy = 1, all = 1;
    Values bridge, extras, effects, avg, b;
    std::map<std::string, Values> by_sector;
    auto series = json::array();
    auto lowest = std::min_element(intervals.begin(), intervals.end(),
                                   [](auto &a, auto &b) { return a.market < b.market; });
    json sector_shocks = json::object();
    for (auto &p : pos)
        if (p.at("kind") == "stock") {
            auto k = str(p, "sector");
            if (lowest->replay_shocks.contains(k))
                sector_shocks[k] = lowest->replay_shocks.at(k);
        }
    market_drop = {{"equity", lowest->market}, {"sectors", sector_shocks}};
    out["replay_date"] = lowest->date;
    for (size_t i = 0; i < n; ++i) {
        auto &d = intervals[i];
        auto linked = growth * suffix[i + 1], linked_policy = growth * policy_suffix[i + 1];
        add_scaled(bridge, d.main, linked);
        add_scaled(extras, d.extra, linked_policy);
        add_scaled(avg, d.weights, 1.L / n);
        add_scaled(b, d.policy_weights, 1.L / n);
        Values day;
        for (auto &[name, e] : d.effects) {
            add_scaled(day, e, 1);
            add_scaled(effects, e, linked_policy);
            add_scaled(by_sector[name], e, linked_policy);
        }
        growth *= 1 + d.actual;
        policy *= 1 + d.policy;
        market *= 1 + d.market;
        all *= 1 + d.benchmark;
        series.push_back({{"date", d.date},
                          {"account", growth - 1},
                          {"global", all - 1},
                          {"policy", policy - 1},
                          {"portfolio_return", d.actual},
                          {"global_return", d.benchmark},
                          {"market_return", d.market},
                          {"policy_return", d.policy},
                          {"bridge", d.main},
                          {"effects", day},
                          {"global_weight", linked},
                          {"policy_weight", linked_policy}});
    }
    Real gap = growth - all - sum(bridge),
         policy_gap = growth - policy - sum(effects) - sum(extras);
    require(std::abs(gap) < 1.e-8L && std::abs(policy_gap) < 1.e-8L,
            "Linked Brinson totals mismatch");
    json rows = json::array();
    for (auto &[key, v] : by_sector) {
        rows.push_back({{"sector", key},
                        {"index", industry_indices().contains(key) ? industry_indices().at(key)
                                  : key == cash                    ? "USD"
                                                                   : global},
                        {"weight", avg[key]},
                        {"target", b[key]},
                        {"allocation", v.at("allocation")},
                        {"selection", v.at("selection")},
                        {"interaction", v.at("interaction")},
                        {"total", sum(v)}});
    }
    out.update({{"portfolio", growth - 1},
                {"global", all - 1},
                {"market", market - 1},
                {"policy", policy - 1},
                {"global_active", growth - all},
                {"policy_active", growth - policy},
                {"bridge", bridge},
                {"extras", extras},
                {"effects", effects},
                {"sensitivity", leave_one_out(intervals, first)},
                {"sectors", std::move(rows)},
                {"curve", std::move(series)},
                {"gap", gap},
                {"policy_gap", policy_gap}});
    return out;
}
} // namespace
json drivers_analysis(const json &ledger, const json &receipt, const json &analysis,
                      const StrategyProfile &profile, const DriverData &data,
                      const Reference &total, const DriverOptions &options) {
    if (analysis.empty())
        return json::object();
    auto owner = str(receipt, "account");
    json periods = json::array();
    const json *selected = nullptr;
    for (auto &p : analysis.at("periods")) {
        periods.push_back(p.at("label"));
        if (p.at("label") == options.period)
            selected = &p;
    }
    require(selected, "Unknown driver period");
    auto start = str(*selected, "start"), end = str(*selected, "end");
    std::map<std::string, Day> calendar;
    for (auto &row : analysis.at("daily")) {
        auto day = str(row, "date");
        if (day > end)
            break;
        auto &d = calendar[day];
        d.date = day;
        d.nav = read(row, "nav");
        d.flow = read(row, "flow");
        d.twr = read(row, "return");
    }
    index_ledger(calendar, ledger, owner, end);
    auto u = universe(ledger, calendar, profile, owner);
    std::vector<Stamp> observations;
    auto daily = json::array();
    Values linked, amounts;
    Day opening;
    const auto *prior = &opening;
    size_t i = 0, unmarked = 0;
    Real growth = 1, accrual = 0;
    for (auto &[day, d] : calendar) {
        auto &r = analysis.at("daily").at(i++);
        accrual += read(r.at("parts"), "accrual");
        if (day >= start) {
            auto &s = observations.emplace_back(replay(*prior, d, r, u, profile, owner));
            auto parts = r.at("parts").get<Values>();
            add_scaled(linked, parts, growth / s.base);
            add_scaled(amounts, parts, 1);
            linked["rounding"] += growth * (s.r - s.pnl / s.base);
            bool complete = s.unmarked == 0;
            unmarked += !complete;
            daily.push_back(
                {{"date", day},
                 {"return", s.r},
                 {"base", s.base},
                 {"flow", d.flow},
                 {"opening", s.opening},
                 {"stock_weight", s.opening > 0 ? json(s.stock / s.opening) : json(nullptr)},
                 {"carry_return",
                  complete && s.stock > 0 ? json(s.carry / s.stock) : json(nullptr)}});
            growth *= 1 + s.r;
        }
        prior = &d;
    }
    require(!observations.empty() && calendar.rbegin()->first == end &&
                std::abs(sum(linked) - (growth - 1)) < 1.e-8L,
            "Incomplete attribution period");
    auto pos = positions(*prior, u);
    json replay_shock = nullptr;
    auto brinson = attribution(observations, data, total, options.equity_pct, replay_shock, pos);
    auto stress = stress_view(pos, prior->nav, accrual, options.shock, replay_shock);
    auto model = factor_view(daily, data);
    return {{"period", options.period},
            {"periods", periods},
            {"start", start},
            {"end", end},
            {"observations", daily.size()},
            {"currency", "USD"},
            {"twr", growth - 1},
            {"linked", linked},
            {"amounts", amounts},
            {"profit", sum(amounts)},
            {"unmarked", unmarked},
            {"classification_date", profile.vintage},
            {"brinson", std::move(brinson)},
            {"factors", std::move(model)},
            {"stress", std::move(stress)},
            {"daily", std::move(daily)}};
}
} // namespace reach
