#include "budget.hpp"
#include "flex_days.hpp"
#include <numeric>

namespace reach::budget {
namespace {
using flex_days::read;
constexpr Real eps = 1.e-14L;
constexpr int levels[] = {9500, 9750, 9900};
struct Tail {
    Real var = 0, es = 0, mass = 0;
    Vector weights;
    bool available = false;
};
// Inverse empirical CDF for losses. Give every tie at the ES boundary
// the same fractional weight, including when a whole number of days fits.
Tail tail(const Vector &r, int bp) {
    Tail t;
    const size_t n = r.size(), units = n * static_cast<size_t>(10000 - bp);
    t.mass = static_cast<Real>(units) / 10000;
    if (units < 10000)
        return t;
    t.available = true;
    auto sorted = r;
    std::sort(sorted.begin(), sorted.end());
    t.var = -sorted.at(units / 10000);
    auto boundary = sorted.at((units - 1) / 10000);
    auto [a, b] = std::equal_range(sorted.begin(), sorted.end(), boundary);
    auto fraction = (t.mass - (a - sorted.begin())) / (b - a);
    for (auto x : r) {
        auto w = (x < boundary ? 1.L : x == boundary ? fraction : 0.L) / t.mass;
        t.weights.push_back(w);
        t.es -= x * w;
    }
    require(t.es + 1.e-10L >= t.var &&
                std::abs(std::accumulate(t.weights.begin(), t.weights.end(), 0.L) - 1) < 1.e-9L,
            "Invalid empirical tail");
    return t;
}
json report(const Tail &t, Real nav, int level) {
    json out = {{"confidence_bp", level},
                {"effective_days", t.mass},
                {"issue", t.available ? "" : "short_tail"},
                {"var", nullptr},
                {"es", nullptr},
                {"var_usd", nullptr},
                {"es_usd", nullptr}};
    if (t.available) {
        out["var"] = t.var;
        out["es"] = t.es;
        if (nav > 0) {
            out["var_usd"] = t.var * nav;
            out["es_usd"] = t.es * nav;
        }
    }
    return out;
}
Real sum(const Vector &v) {
    return std::accumulate(v.begin(), v.end(), 0.L);
}
json check_limit(const json &limits, const std::string &key, const json &observed) {
    json cap = limits.contains(key) ? limits.at(key) : json(nullptr);
    json gap = nullptr;
    if (cap.is_number() && observed.is_number())
        gap = cap.get<Real>() - observed.get<Real>();
    return {{"cap", cap},
            {"remaining", gap},
            {"breach", gap.is_number() ? json(gap.get<Real>() < 0) : json(nullptr)}};
}
json backtest(const Sample &s, int level) {
    // Lagged thresholds only. Use previous 250 returns, never the test day.
    constexpr size_t length = 250;
    size_t tests = 0, exceptions = 0;
    json breaches = json::array();
    for (size_t i = length; i < s.returns.size(); ++i) {
        Vector train(s.returns.begin() + (i - length), s.returns.begin() + i);
        auto k = static_cast<size_t>(10000 - level) * length / 10000;
        std::nth_element(train.begin(), train.begin() + k, train.end());
        ++tests;
        if (s.returns[i] < train[k]) {
            ++exceptions;
            breaches.push_back({{"date", s.dates[i]}, {"var", -train[k]}, {"loss", -s.returns[i]}});
        }
    }
    return {{"lookback", length},
            {"observations", tests},
            {"exceptions", exceptions},
            {"frequency", tests ? json(Real(exceptions) / tests) : json(nullptr)},
            {"events", std::move(breaches)}};
}
} // namespace
Settings settings(const json &input) {
    require(input.is_object(), "Expected budget inputs");
    for (auto &[key, _] : input.items())
        require(key == "basis" || key == "dimension" || key == "period" || key == "window" ||
                    key == "confidence_bp" || key == "targets" || key == "limits" || key == "joint",
                "Unknown budget setting");
    auto integer = [&](const char *k, int fallback) {
        if (!input.contains(k))
            return fallback;
        require(input.at(k).is_number_integer() && input.at(k) > 0 && input.at(k) <= 10000,
                "Invalid risk setting");
        return input.at(k).get<int>();
    };
    Settings o;
    o.confidence = integer("confidence_bp", 9500);
    require(o.confidence == 9500 || o.confidence == 9750 || o.confidence == 9900,
            "Unsupported tail level");
    o.window = integer("window", 60);
    require(o.window == 30 || o.window == 60 || o.window == 120 || o.window == 252,
            "Unsupported regression window");
    o.period = input.value("period", "ALL");
    o.dimension = input.value("dimension", "sector");
    strategy_options(o.dimension, o.period, "60");
    o.basis = input.value("basis", "history");
    require(o.basis == "history" || o.basis == "snapshot", "Unsupported risk basis");
    o.targets = input.value("targets", json::object());
    o.limits = input.value("limits", json::object());
    require(o.targets.is_object() && o.targets.size() <= 1024 && o.limits.is_object(),
            "Invalid budget objects");
    Real total = 0;
    for (auto &[k, x] : o.targets.items()) {
        require(!k.empty() && x.is_number() && x >= 0 && x <= 1, "Invalid target share");
        total += x.get<Real>();
    }
    require(o.targets.empty() || std::abs(total - 1) < 1.e-8L, "Target shares must sum to one");
    for (auto &[k, x] : o.limits.items())
        require((k == "volatility" || k == "var" || k == "es") && x.is_number() && x > 0 &&
                    x <= 100,
                "Invalid risk limit");
    o.joint = input.value("joint", json::object());
    require(o.joint.is_object(), "Expected joint assumptions");
    return o;
}

json measure(const Sample &s, Real nav, const Settings &o) {
    const auto &r = s.returns;
    const size_t n = r.size();
    require(s.dates.size() == n && !s.parts.empty(), "Missing risk series");
    if (!o.targets.empty()) {
        require(o.targets.size() == s.parts.size(), "Budget group count changed");
        for (auto &[key, _] : s.parts)
            require(o.targets.contains(key), "Budget group mismatch");
    }
    Vector check(n);
    for (const auto &[_, v] : s.parts) {
        require(v.size() == n, "Mismatched risk series");
        for (size_t i = 0; i < n; ++i)
            check[i] += v[i];
    }
    for (size_t i = 0; i < n; ++i)
        require(std::isfinite(r[i]) && std::abs(check[i] - r[i]) < 1.e-8L &&
                    (i == 0 || s.dates[i] > s.dates[i - 1]),
                "Daily risk sources mismatch");
    auto chosen = tail(r, o.confidence);
    json out = {{"count", n},
                {"issue", n ? "" : "no_overlap"},
                {"volatility", nullptr},
                {"from", n ? json(s.dates.front()) : json(nullptr)},
                {"to", n ? json(s.dates.back()) : json(nullptr)},
                {"levels", json::array()},
                {"selected", report(chosen, nav, o.confidence)},
                {"influence", nullptr},
                {"tail_days", json::array()},
                {"groups", json::array()},
                {"policy", o.targets.empty() ? "equal" : "manual"}};
    for (int level : levels)
        out["levels"].push_back(
            report(level == o.confidence ? chosen : tail(r, level), nav, level));
    Real mean = n ? sum(r) / n : 0, ss = 0;
    size_t skip = 0;
    for (size_t i = 0; i < n; ++i) {
        ss += (r[i] - mean) * (r[i] - mean);
        if (std::abs(r[i] - mean) > std::abs(r[skip] - mean))
            skip = i;
        if (chosen.available && chosen.weights[i] > 0)
            out["tail_days"].push_back({{"date", s.dates[i]},
                                        {"loss", -r[i]},
                                        {"weight", chosen.weights[i]},
                                        {"effect", -r[i] * chosen.weights[i]}});
    }
    auto &days = out["tail_days"];
    std::stable_sort(days.begin(), days.end(),
                     [](auto &a, auto &b) { return a.at("loss") > b.at("loss"); });
    Real vol = n > 1 ? std::sqrt(252 * ss / (n - 1)) : 0;
    if (n > 1)
        out["volatility"] = vol;
    bool variable = vol > eps;
    if (variable) {
        auto remaining = r;
        remaining.erase(remaining.begin() + skip);
        auto v = report(tail(remaining, o.confidence), nav, o.confidence);
        v["excluded"] = s.dates[skip];
        v["return"] = r[skip];
        v["variance_share"] = (r[skip] - mean) * (r[skip] - mean) / ss;
        if (n > 2) {
            auto avg = sum(remaining) / remaining.size();
            Real m2 = 0;
            for (auto x : remaining)
                m2 += (x - avg) * (x - avg);
            v["volatility"] = std::sqrt(252 * m2 / (n - 2));
        } else
            v["volatility"] = nullptr;
        out["influence"] = std::move(v);
    }
    Real total = 0, shortfall = 0;
    for (auto &[key, series] : s.parts) {
        Real target = o.targets.empty() ? 1.L / s.parts.size() : o.targets.at(key).get<Real>();
        Real avg = n ? sum(series) / n : 0, cov = 0, es = 0;
        for (size_t i = 0; i < n; ++i) {
            cov += (series[i] - avg) * (r[i] - mean);
            if (chosen.available)
                es -= chosen.weights[i] * series[i];
        }
        auto share = variable ? cov / ss : 0;
        total += share;
        shortfall += es;
        json g = {{"key", key},
                  {"name", s.names.at(key)},
                  {"target", target},
                  {"vol_share", variable ? json(share) : json(nullptr)},
                  {"vol_contribution", variable ? json(share * vol) : json(nullptr)},
                  {"vol_gap", variable ? json(share - target) : json(nullptr)},
                  {"es_contribution", chosen.available ? json(es) : json(nullptr)},
                  {"es_share", nullptr},
                  {"es_gap", nullptr}};
        if (chosen.available && chosen.es > eps) {
            g["es_share"] = es / chosen.es;
            g["es_gap"] = es / chosen.es - target;
        }
        out["groups"].push_back(g);
    }
    require((!variable || std::abs(total - 1) < 1.e-7L) &&
                (!chosen.available || std::abs(shortfall - chosen.es) < 1.e-8L),
            "Risk allocation does not reconcile");
    for (auto key : {"volatility", "var", "es"})
        out["limits"][key] = check_limit(o.limits, key,
                                         std::string(key) == "volatility" ? out["volatility"]
                                                                          : out["selected"][key]);
    return out;
}

json rolling(const json &rows, const DriverData &refs, int window) {
    require(window >= 30 && window <= 252, "Invalid regression window");
    json result = {
        {"issue", refs.factor_issue}, {"window", window}, {"vintage", refs.factor_vintage}};
    if (!refs.factor_issue.empty())
        return result;
    for (auto key : {"account", "stocks"}) {
        std::vector<drivers::Observation> span;
        const auto field = std::string(key) == "account" ? "return" : "carry_return";
        auto curve = json::array();
        json last = nullptr;
        size_t count = 0, streak = 0, longest = 0, invalid = 0;
        for (auto &row : rows) {
            auto day = str(row, "date");
            auto it = refs.factors.find(day);
            json point = {{"date", day}};
            if (it == refs.factors.end() || !row.at(field).is_number()) {
                span.clear();
                streak = 0;
            } else {
                longest = std::max(longest, ++streak);
                span.push_back({day, read(row, field), it->second});
                if (span.size() > static_cast<size_t>(window))
                    span.erase(span.begin());
                if (span.size() == static_cast<size_t>(window)) {
                    auto fit = drivers::regression(span);
                    if (fit.at("issue") == "") {
                        ++count;
                        point["from"] = fit.at("from");
                        point["r2"] = fit.at("r2");
                        point["adjusted_r2"] = fit.at("adjusted_r2");
                        point["residual_vol"] = fit.at("residual_vol");
                        for (auto &v : fit.at("coefficients")) {
                            auto k = str(v, "factor");
                            point[k] = v.at("beta");
                            point[k + "_se"] = v.at("se");
                            point[k + "_t"] = v.at("t");
                        }
                        last = std::move(fit);
                    } else {
                        point["issue"] = fit.at("issue");
                        ++invalid;
                    }
                }
            }
            curve.push_back(std::move(point));
        }
        result[key] = {{"valid", count},
                       {"longest", longest},
                       {"invalid", invalid},
                       {"last", std::move(last)},
                       {"curve", std::move(curve)}};
    }
    return result;
}

namespace {
struct Proxy {
    std::string key, code, ccy;
    Real weight;
};
// Final stock weights use USD sector price proxies (FX is already embedded).
// Only non-USD cash is separately exposed to spot FX in this replay.
Sample replay(const json &daily, const json &stress, const json &ledger, const std::string &owner,
              const StrategyProfile &profile, const DriverData &refs, json &info) {
    Sample s;
    auto nav = read(stress, "nav");
    std::vector<Proxy> proxies;
    json mapping = json::array();
    auto unavailable = [&](std::string code) {
        info["issue"] = code;
        return Sample{};
    };
    if (nav <= 0)
        return unavailable("no_equity");
    for (auto &p : stress.at("positions")) {
        auto k = str(p, "id"), c = str(p, "currency"), name = str(p, "symbol"),
             sector = str(p, "sector");
        if (p.at("kind") == "cash" && c == "USD")
            continue;
        bool stock = p.at("kind") == "stock";
        auto code = stock ? (industry_indices().contains(sector) ? industry_indices().at(sector)
                                                                 : "NASDAQNQGI")
                          : c + "USD";
        auto w = read(p, "value") / nav;
        if (!w)
            continue;
        if (stock && !refs.prices.contains(code))
            return unavailable("missing_prices");
        proxies.push_back({k, code, stock ? "" : c, w});
        s.parts[k] = {};
        s.names[k] = stock ? name : c + " · 现金";
        mapping.push_back({{"key", k}, {"name", s.names[k]}, {"proxy", code}, {"weight", w}});
    }
    info["mapping"] = mapping;
    if (proxies.empty())
        return unavailable("no_exposure");
    std::map<std::string, std::map<std::string, Real>> fx;
    for (auto &p : proxies)
        if (!p.ccy.empty() && profile.historical_fx.contains(p.ccy)) {
            auto &series = profile.historical_fx.at(p.ccy);
            require(series.is_object(), "Invalid proxy rate series");
            for (auto &[day, val] : series.items()) {
                if (day > daily.back().at("date").get<std::string>())
                    continue;
                date(day);
                require(val.is_number() && val > 0 && val < 1e10, "Invalid historical FX");
                fx[p.ccy][day] = val.get<Real>();
            }
        }
    for (auto &row : ledger.at("fx")) {
        if (row.value("account", "") != owner || row.value("source", "") != "IBKR Flex history" ||
            row.at("date") > daily.back().at("date"))
            continue;
        auto &v = fx[str(row, "currency")][str(row, "date")];
        auto rate = flex_days::local(row, "rate");
        require(rate > 0 && (!v || std::abs(v - rate) < 1.e-10L),
                "Proxy and ledger rates disagree");
        v = rate;
    }
    for (size_t i = 1; i < daily.size(); ++i) {
        auto a = str(daily.at(i - 1), "date"), d = str(daily.at(i), "date");
        Vector parts;
        auto step = [&](auto &col, Real weight) {
            if (col.contains(d) && col.contains(a))
                parts.push_back(weight * (static_cast<Real>(col.at(d)) / col.at(a) - 1));
        };
        for (auto &p : proxies) {
            if (p.ccy.empty())
                step(refs.prices.at(p.code), p.weight);
            else
                step(fx[p.ccy], p.weight);
        }
        if (parts.size() != proxies.size())
            continue;
        s.dates.push_back(d);
        s.returns.push_back(sum(parts));
        for (size_t j = 0; j < parts.size(); ++j)
            s.parts.at(proxies[j].key).push_back(parts[j]);
    }
    info["omitted"] = daily.size() - 1 - s.dates.size();
    return s;
}
} // namespace
json analyze(const json &ledger, const json &receipt, const json &analysis,
             const StrategyProfile &profile, const DriverData &refs, const Reference &index,
             const Settings &o) {
    if (analysis.empty())
        return json::object();
    DriverOptions driver;
    driver.period = o.period;
    auto projection = drivers_analysis(ledger, receipt, analysis, profile, refs, index, driver);
    auto &days = projection.at("daily");
    auto &stress = projection.at("stress");
    auto nav = read(stress, "nav");
    auto risk = flex_risk(analysis, index, Reference{"ZERO", "", "", {}}, 20);
    Sample history;
    auto groups =
        strategy_analysis(ledger, receipt, analysis, risk,
                          strategy_options(o.dimension, o.period, "60"), profile, &history.parts);
    for (auto &g : groups.at("groups"))
        history.names[str(g, "key")] = str(g, "name");
    for (auto &r : days) {
        history.dates.push_back(str(r, "date"));
        history.returns.push_back(read(r, "return"));
    }
    json info = {{"issue", ""},
                 {"vintage", refs.price_vintage},
                 {"omitted", nullptr},
                 {"mapping", json::array()}};
    auto proxy = replay(days, stress, ledger, str(receipt, "account"), profile, refs, info);
    auto other = o;
    other.targets = json::object();
    json realized = measure(history, nav, o.basis == "history" ? o : other);
    realized["backtest"] = backtest(history, o.confidence);
    if (!proxy.parts.empty())
        info.update(measure(proxy, nav, o.basis == "snapshot" ? o : other));
    else
        require(o.basis != "snapshot" || o.targets.empty(), "No proxy history for targets");
    return {{"basis", o.basis},
            {"dimension", o.dimension},
            {"confidence_bp", o.confidence},
            {"window", o.window},
            {"period", o.period},
            {"periods", projection.at("periods")},
            {"start", projection.at("start")},
            {"end", projection.at("end")},
            {"currency", "USD"},
            {"nav", nav},
            {"history", std::move(realized)},
            {"snapshot", std::move(info)},
            {"unassigned", groups.at("unassigned")},
            {"unmarked", projection.at("unmarked")},
            {"rolling", rolling(days, refs, o.window)},
            {"joint", joint_stress(stress, o.joint)}};
}
} // namespace reach::budget
