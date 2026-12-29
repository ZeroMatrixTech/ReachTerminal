#include "strategy.hpp"
#include "flex_days.hpp"
#include <optional>

namespace reach {
StrategyOptions strategy_options(std::string dimension, std::string period, std::string window) {
    static const std::set<std::string> dimensions{"strategy", "sector",  "industry",  "country",
                                                  "currency", "holding", "instrument"};
    require(dimensions.contains(dimension) &&
                (window == "20" || window == "60" || window == "120" || window == "252") &&
                std::regex_match(period, std::regex("ALL|[0-9]{4}|(1|3|5|10)Y")),
            "Invalid strategy settings");
    return {dimension, period, static_cast<size_t>(std::stoi(window))};
}
namespace {
using namespace flex_days;
using Rate = std::optional<Real>;
using Series = std::vector<Rate>;
constexpr Real eps = 1.e-14L;
json value(Rate x) {
    return x ? json(*x) : json(nullptr);
}
struct Pair {
    size_t n = 0;
    Real x = 0, y = 0, xx = 0, yy = 0, xy = 0;
    void push(Real a, Real b) {
        ++n;
        Real dx = a - x, dy = b - y;
        x += dx / n;
        y += dy / n;
        xx += dx * (a - x);
        yy += dy * (b - y);
        xy += dx * (b - y);
    }
    Real sd() const {
        return n > 1 ? std::sqrt(std::max(0.L, xx) / (n - 1)) : 0;
    }
    bool variable() const {
        return n > 1 && yy > eps * eps * (n - 1);
    }
    Rate beta() const {
        return variable() ? Rate(xy / yy) : Rate();
    }
    json corr() const {
        return {{"n", n},
                {"r", variable() && sd() > eps
                          ? json(std::clamp(xy / std::sqrt(xx * yy), -1.L, 1.L))
                          : json(nullptr)}};
    }
};
json correlation(const Series &a, const Series &b) {
    Pair p;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] && b[i])
            p.push(*a[i], *b[i]);
    return p.corr();
}
// Each endpoint uses either N consecutive statement returns (Sharpe) or
// N actual common-close intervals (beta). Missing exposure breaks the window.
json rolling(const Series &returns, const json &period, size_t window) {
    const auto &curve = period.at("curve"), &market = period.at("comparison").at("curve");
    auto result = json::array();
    std::deque<std::pair<Real, Real>> common;
    std::deque<Real> excess;
    bool anchored = !market.empty() && market.front().at("date") < curve.front().at("date");
    size_t j = anchored ? 1 : 0;
    Real growth = 1;
    bool complete = true;
    for (size_t i = 0; i < curve.size(); ++i) {
        auto day = str(curve[i], "date");
        auto r = returns[i];
        Rate sharpe, beta;
        if (r && curve[i].at("hurdle").is_number()) {
            excess.push_back(*r - read(curve[i], "hurdle"));
            if (excess.size() > window)
                excess.pop_front();
            if (excess.size() == window) {
                Pair p;
                for (auto x : excess)
                    p.push(x, x);
                if (p.sd() > eps)
                    sharpe = std::sqrt(252.L) * p.x / p.sd();
            }
        } else
            excess.clear();
        if (r)
            growth *= 1 + *r;
        else
            complete = false;
        if (j < market.size() && day == str(market[j], "date")) {
            if (j > 0 && complete) {
                Real b = read(market[j], "benchmark") / read(market[j - 1], "benchmark") - 1;
                common.emplace_back(growth - 1, b);
                if (common.size() > window)
                    common.pop_front();
                if (common.size() == window) {
                    Pair p;
                    for (auto [a, m] : common)
                        p.push(a, m);
                    beta = p.beta();
                }
            } else
                common.clear();
            growth = 1;
            complete = true;
            ++j;
        }
        result.push_back({{"date", day}, {"sharpe", value(sharpe)}, {"beta", value(beta)}});
    }
    return result;
}
struct Instrument {
    std::string symbol, currency, country, sector, industry, match, kind;
};
std::string age(int n) {
    if (n < 7)
        return "0–6 天";
    if (n < 30)
        return "7–29 天";
    if (n < 90)
        return "30–89 天";
    if (n < 365)
        return "90–364 天";
    return "365 天以上";
}
struct Batch {
    std::string id, key, opened, strategy;
    Money quantity;
    Real prior = 0;
};
struct Cell {
    Real pnl = 0, stock = 0, capital = 0, fees = 0;
    void execution(Real change, Real base, Real fee = 0) {
        pnl += change - fee;
        stock += change - fee;
        capital += base;
        fees += fee;
    }
};
using Slice = std::map<std::string, Cell>;
struct Group {
    Real pnl = 0, linked = 0, fees = 0, stock = 0, growth = 1;
    size_t exposed = 0;
    Series returns, contribution;
    Pair risk;
};
const std::string other = "account";
struct Replay {
    const StrategyProfile &profile;
    std::string dimension, account;
    std::map<std::string, Instrument> instruments;
    std::map<std::string, std::string> names{{other, "现金与账户项目"}};
    std::vector<Batch> lots;
    std::map<std::pair<std::string, std::string>, std::deque<size_t>> queues;
    using Holdings = std::map<std::string, std::vector<std::pair<size_t, Money>>>;
    std::map<std::string, Holdings> snapshots;
    json purchases = json::array(), sales = json::array(), contracts = json::array();
    size_t unassigned = 0, specific = 0;
    Replay(const StrategyProfile &p, const std::string &dim, const std::string &owner)
        : profile(p), dimension(dim), account(owner) {}
    std::string group(std::string prefix, const std::string &key, const std::string &display = "") {
        auto k = prefix + ":" + key;
        names[k] = display.empty() ? key : display;
        return k;
    }
    std::string bucket(const std::string &id, const Batch *lot, const std::string &day) {
        auto &s = instruments.at(id);
        if (dimension == "instrument")
            return group("symbol", id, s.symbol + " · " + s.currency);
        if (dimension == "currency")
            return group("ccy", s.currency);
        if (dimension == "country")
            return group("country", s.country);
        if (dimension == "industry" || dimension == "sector")
            return group(dimension, dimension == "sector" ? s.sector : s.industry);
        if (!lot)
            return other;
        if (dimension == "holding")
            return group("age", age(days(lot->opened, day)));
        return lot->strategy == "unallocated" ? group("unallocated", "", "未分配")
                                              : group("tag", lot->strategy);
    }
    void add_contract(const json &t, const json &ins) {
        auto id = str(t, "instrument"), c = str(t, "currency"), sym = str(ins, "symbol");
        if (instruments.contains(id))
            return;
        Instrument s{sym, c, "未知", "未知", "未知", "unknown", ""};
        if (profile.instruments.contains(id)) {
            auto &m = profile.instruments.at(id);
            require(str(m, "symbol") == sym && str(m, "currency") == c &&
                        str(m, "first") == str(t, "date") &&
                        str(t, "id") == "ibkr:" + account + ":" + str(m, "trade"),
                    "Classification does not match opening trade");
            s.country = str(m, "country");
            s.match = str(m, "match");
            s.kind = m.value("kind", "");
            s.sector = str(m, "sector");
            s.industry = str(m, "industry");
        }
        instruments[id] = s;
        contracts.push_back({{"key", id},
                             {"symbol", sym},
                             {"currency", c},
                             {"country", s.country},
                             {"match", s.match},
                             {"sector", s.sector},
                             {"industry", s.industry},
                             {"override", profile.labels.value(id, "")}});
    }
    void trade(Slice &cells, const Day &day, const json &t) {
        auto id = str(t, "instrument"), original = str(t, "strategy"), c = str(t, "currency");
        auto n = dec(t, "quantity");
        Real gross = static_cast<Real>(product(n, dec(t, "price"))) / scale * day.rate(c);
        Real fee = local(t, "fee") * day.rate(c);
        auto &q = queues[{id, original}];
        if (n > 0) {
            std::string prefix = "ibkr:" + account + ":", tid = str(t, "id");
            require(tid.starts_with(prefix) && tid.size() > prefix.size(),
                    "Invalid Flex execution identity");
            auto key = "buy:" + tid.substr(prefix.size());
            auto strategy = profile.labels.value(key, profile.labels.value(id, original));
            unassigned += strategy == "unallocated";
            q.push_back(lots.size());
            auto &lot = lots.emplace_back(id, key, day.date, strategy, n);
            purchases.push_back({{"key", key},
                                 {"instrument", id},
                                 {"symbol", instruments.at(id).symbol},
                                 {"date", day.date},
                                 {"sequence", t.at("sequence")},
                                 {"quantity", number(n)},
                                 {"override", profile.labels.value(key, "")},
                                 {"strategy", strategy},
                                 {"original", original}});
            cells[bucket(id, &lot, day.date)].execution(-gross, gross, fee);
        } else {
            bool sl = t.value("specific_lot", false);
            specific += sl;
            Money left = -n;
            while (left) {
                require(!q.empty(), "Insufficient FIFO shares for strategy analysis");
                auto &lot = lots.at(q.front());
                auto take = std::min(left, lot.quantity);
                Real part = static_cast<Real>(take) / (-n);
                cells[bucket(id, &lot, day.date)].execution(-gross * part, 0, fee * part);
                lot.quantity -= take;
                left -= take;
                sales.push_back({{"key", lot.key},
                                 {"date", day.date},
                                 {"opened", lot.opened},
                                 {"days", days(lot.opened, day.date)},
                                 {"symbol", instruments.at(id).symbol},
                                 {"quantity", number(take)},
                                 {"strategy", lot.strategy},
                                 {"specific", sl}});
                if (lot.quantity == 0)
                    q.pop_front();
            }
        }
    }
    void cash(Slice &cells, const Day &day, const json &row) {
        auto kind = str(row, "kind"), c = str(row, "currency");
        if (kind == "deposit" || kind == "withdrawal" || kind == "fx_transfer")
            return;
        auto amount = local(row, "amount") * day.rate(c);
        auto key = str(row, "id");
        if (dimension == "currency") {
            cells[group("ccy", c)].pnl += amount;
            return;
        }
        auto prefix = "ibkr-cash:" + account + ":";
        if (key.starts_with(prefix) && profile.cash.contains(key.substr(prefix.size()))) {
            auto &m = profile.cash.at(key.substr(prefix.size()));
            auto id = str(m, "instrument");
            require(str(m, "date") == day.date && str(m, "currency") == c &&
                        dec(m, "amount") == dec(row, "amount"),
                    "Cash classification mismatch");
            if (instruments.contains(id)) {
                if (dimension != "strategy" && dimension != "holding") {
                    cells[bucket(id, nullptr, day.date)].pnl += amount;
                    return;
                }
                // Entitlement at the close preceding ex-date, not payment-day inventory.
                auto ex = m.value("ex", "");
                auto it = snapshots.lower_bound(ex);
                if (!ex.empty() && ex <= day.date && it != snapshots.begin() &&
                    str(m, "known") <= day.date) {
                    const auto &h = std::prev(it)->second;
                    if (h.contains(id)) {
                        Money total = 0;
                        for (auto [_, qty] : h.at(id))
                            total = add(total, qty);
                        for (auto [i, qty] : h.at(id))
                            cells[bucket(id, &lots.at(i), ex)].pnl += amount * qty / total;
                        return;
                    }
                }
            }
        }
        cells[other].pnl += amount;
    }
    Slice next(const Day &prev, Day &d, const json &parts,
               const std::map<std::string, const json *> &ins) {
        Slice cells;
        auto &account_cell = cells[other];
        account_cell.pnl =
            read(parts, "fx_execution") + read(parts, "accrual") + read(parts, "rounding");
        for (auto &[c, n] : prev.cash)
            if (n != 0 && c != "USD")
                cells[dimension == "currency" ? group("ccy", c) : other].pnl +=
                    n * (d.rate(c) - prev.rate(c));
        for (auto &[_, q] : queues)
            for (auto i : q) {
                auto &l = lots.at(i);
                cells[bucket(l.id, &l, d.date)].execution(-l.prior, l.prior);
            }
        std::sort(d.trades.begin(), d.trades.end(),
                  [](auto a, auto b) { return a->at("sequence") < b->at("sequence"); });
        for (auto t : d.trades) {
            add_contract(*t, *ins.at(str(*t, "instrument")));
            trade(cells, d, *t);
        }
        auto &snapshot = snapshots[d.date];
        for (auto &[_, q] : queues)
            for (auto i : q) {
                auto &l = lots.at(i);
                snapshot[l.id].emplace_back(i, l.quantity);
            }
        require(snapshot.size() == d.shares.size(), "Strategy close count mismatch");
        for (auto &[id, n] : d.shares) {
            auto close = prorate(product(n, d.marks.at(id)), 100, scale) / 100.L *
                         d.rate(instruments.at(id).currency);
            Money total = 0;
            for (auto [i, qty] : snapshot.at(id)) {
                auto &lot = lots.at(i);
                total = add(total, qty);
                lot.prior = close * qty / n;
                cells[bucket(id, &lot, d.date)].execution(lot.prior, 0);
            }
            require(total == n, "Strategy quantity mismatch");
        }
        for (auto f : d.flows)
            cash(cells, d, *f);
        return cells;
    }
};
} // namespace

json strategy_analysis(const json &ledger, const json &receipt, const json &analysis,
                       const json &risk, const StrategyOptions &options,
                       const StrategyProfile &profile, ContributionSeries *daily) {
    if (analysis.empty())
        return json::object();
    auto owner = str(receipt, "account");
    auto labels = json::array();
    const json *selected = nullptr;
    for (auto &p : risk.at("periods")) {
        labels.push_back(p.at("label"));
        if (p.at("label") == options.period)
            selected = &p;
    }
    require(selected, "Unknown strategy period");
    auto &period = *selected;
    const auto start = str(period, "start"), end = str(period, "end");
    Replay replay(profile, options.dimension, owner);
    std::map<std::string, Day> calendar;
    std::map<std::string, const json *> ins;
    for (auto &v : ledger.at("instruments"))
        ins.emplace(str(v, "id"), &v);
    for (auto &row : analysis.at("daily")) {
        auto key = str(row, "date");
        if (key > end)
            break;
        auto &d = calendar[key];
        d.date = key;
        d.nav = read(row, "nav");
        d.flow = read(row, "flow");
        d.twr = read(row, "return");
    }
    index_ledger(calendar, ledger, owner, end);
    Day opening;
    const Day *prior = &opening;
    std::map<std::string, Group> groups;
    Series account;
    Pair total;
    Real growth = 1, profit = 0, max_gap = 0, max_adjustment = 0;
    size_t i = 0;
    const size_t count = period.at("curve").size();
    for (auto &[day, d] : calendar) {
        const auto &row = analysis.at("daily").at(i++);
        auto cells = replay.next(*prior, d, row.at("parts"), ins);
        auto base = prior->nav + d.flow;
        prior = &d;
        if (day < start)
            continue;
        require(day == str(period.at("curve").at(account.size()), "date") && base > 0,
                "Strategy calendar mismatch");
        auto pnl = read(row, "pnl");
        Real gap = pnl, stock = 0, fees = 0;
        for (auto &[_, cell] : cells) {
            gap -= cell.pnl;
            stock += cell.stock;
            fees += cell.fees;
        }
        auto &parts = row.at("parts");
        require(std::abs(gap) < tolerance &&
                    std::abs(stock + fees - read(parts, "stock_price") - read(parts, "stock_fx")) <
                        tolerance &&
                    std::abs(fees + read(parts, "stock_commission")) < tolerance,
                "Strategy P&L does not reconcile");
        max_gap = std::max(max_gap, std::abs(gap));
        auto adjustment = d.twr - pnl / base;
        max_adjustment = std::max(max_adjustment, std::abs(adjustment));
        cells[other].pnl += gap;
        for (auto &[key, v] : cells) {
            auto &g = groups[key];
            if (g.returns.empty()) {
                g.returns.resize(count);
                g.contribution.resize(count, 0);
            }
            const auto idx = account.size();
            g.pnl += v.pnl;
            g.fees += v.fees;
            g.stock += v.stock;
            Real c = v.pnl / base + (key == other ? adjustment : 0);
            g.contribution[idx] = c;
            g.linked += growth * c;
            if (v.capital > 0) {
                auto r = v.stock / v.capital;
                g.returns[idx] = r;
                g.growth *= 1 + r;
                ++g.exposed;
            }
        }
        account.push_back(d.twr);
        total.push(d.twr, d.twr);
        profit += pnl;
        growth *= 1 + d.twr;
    }
    require(account.size() == count && count > 0, "Missing strategy observations");
    for (size_t j = 0; j < replay.lots.size(); ++j)
        replay.purchases[j]["remaining"] = number(replay.lots[j].quantity);
    json rows = json::array(), matrix = json::array(), contributions = json::array();
    Real risk_sum = 0, linked = 0, dollars = 0;
    auto volatility = total.sd() * std::sqrt(252.L);
    // Diagnostic only. Re-center both series after dropping the largest squared
    // deviation. Keep the actual sequence and all linked performance untouched.
    size_t shock = 0;
    for (size_t j = 1; j < count; ++j)
        if (std::abs(*account[j] - total.x) > std::abs(*account[shock] - total.x))
            shock = j;
    auto shock_return = *account[shock] - total.x;
    json influential = nullptr;
    if (total.variable())
        influential = {{"date", period.at("curve")[shock].at("date")},
                       {"variance_share", shock_return * shock_return / total.xx},
                       {"return", *account[shock]}};
    std::vector<std::string> keys;
    for (auto &[key, g] : groups) {
        keys.push_back(key);
        for (size_t j = 0; j < account.size(); ++j)
            g.risk.push(*g.contribution[j], *account[j]);
    }
    std::stable_sort(keys.begin(), keys.end(), [&](const auto &a, const auto &b) {
        if (a == other || b == other)
            return b == other && a != b;
        return std::abs(groups.at(a).linked) > std::abs(groups.at(b).linked);
    });
    // Avoid quadratic output for large portfolios. Preserve every group in attribution.
    size_t matrix_size = std::min<size_t>(keys.size(), 64);
    for (auto &key : keys) {
        auto &g = groups.at(key);
        auto share = g.risk.beta();
        if (daily) {
            auto &values = (*daily)[key];
            values.reserve(count);
            for (auto v : g.contribution)
                values.push_back(*v);
        }
        Pair excluding;
        for (size_t j = 0; j < count; ++j)
            if (j != shock)
                excluding.push(*g.contribution[j], *account[j]);
        if (share)
            risk_sum += *share;
        linked += g.linked;
        dollars += g.pnl;
        rows.push_back(
            {{"key", key},
             {"name", replay.names.at(key)},
             {"profit", g.pnl},
             {"linked", g.linked},
             {"fees", g.fees},
             {"stock_profit", g.stock},
             {"active_days", g.exposed},
             {"price_return", g.exposed ? json(g.growth - 1) : json(nullptr)},
             {"risk_share", value(share)},
             {"risk_ex_shock", total.variable() ? value(excluding.beta()) : json(nullptr)},
             {"vol_contribution", share ? json(*share * volatility) : json(nullptr)},
             {"rolling", g.exposed >= options.window ? rolling(g.returns, period, options.window)
                                                     : json::array()}});
        if (matrix.size() >= matrix_size)
            continue;
        json a = json::array(), b = json::array();
        for (size_t j = 0; j < matrix_size; ++j) {
            auto &h = groups.at(keys[j]);
            a.push_back(correlation(g.returns, h.returns));
            b.push_back(correlation(g.contribution, h.contribution));
        }
        matrix.push_back(std::move(a));
        contributions.push_back(std::move(b));
    }
    require(std::abs(dollars - profit) < tolerance && std::abs(linked - (growth - 1)) < 1e-8L &&
                (!total.variable() || std::abs(risk_sum - 1) < 1e-7L),
            "Strategy totals do not reconcile");
    return {{"dimension", options.dimension},
            {"period", options.period},
            {"periods", labels},
            {"window", options.window},
            {"start", start},
            {"end", end},
            {"currency", "USD"},
            {"benchmark", risk.at("benchmark")},
            {"rate", risk.at("rate")},
            {"comparison_issue", period.at("comparison").at("issue")},
            {"observations", count},
            {"profit", profit},
            {"twr", growth - 1},
            {"volatility", count > 1 ? json(volatility) : json(nullptr)},
            {"max_pnl_gap", max_gap},
            {"max_return_adjustment", max_adjustment},
            {"influential", influential},
            {"risk_sum", total.variable() ? json(risk_sum) : json(nullptr)},
            {"groups", std::move(rows)},
            {"matrix", std::move(matrix)},
            {"contribution_matrix", std::move(contributions)},
            {"rolling", rolling(account, period, options.window)},
            {"purchases", std::move(replay.purchases)},
            {"sales", std::move(replay.sales)},
            {"unassigned", replay.unassigned},
            {"specific_sales", replay.specific},
            {"classification_date", profile.vintage},
            {"contracts", std::move(replay.contracts)}};
}
} // namespace reach
