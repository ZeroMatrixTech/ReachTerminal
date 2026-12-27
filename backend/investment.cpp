#include "investment.hpp"
#include "flex_days.hpp"
#include <array>
namespace reach {
namespace {
using namespace flex_days;
struct Asset {
    Real price = 0, fx = 0, fees = 0, bought = 0, sold = 0;
    int executions = 0;
    void append(const Asset &trade) {
        price += trade.price;
        fx += trade.fx;
        fees += trade.fees;
        bought += trade.bought;
        sold += trade.sold;
        executions += trade.executions;
    }
};
struct SizeBand {
    int count = 0, large_fee_count = 0;
    Real gross = 0, fees = 0;
};
constexpr std::array<Real, 3> thresholds = {50, 100, 500};
struct Turnover {
    Real bought = 0, sold = 0, buy_fees = 0, sell_fees = 0, fx = 0, fx_fees = 0;
    std::array<SizeBand, thresholds.size() + 1> bands{};
    int buys = 0, sells = 0, conversions = 0;
    void append(const Turnover &v) {
        bought += v.bought;
        sold += v.sold;
        buy_fees += v.buy_fees;
        sell_fees += v.sell_fees;
        fx += v.fx;
        fx_fees += v.fx_fees;
        buys += v.buys;
        sells += v.sells;
        conversions += v.conversions;
        for (size_t i = 0; i < bands.size(); ++i) {
            bands[i].count += v.bands[i].count;
            bands[i].large_fee_count += v.bands[i].large_fee_count;
            bands[i].gross += v.bands[i].gross;
            bands[i].fees += v.bands[i].fees;
        }
    }
};
struct Entry {
    std::string date;
    Real opening = 0, nav = 0, flow = 0, twr = 0, pnl = 0, external = 0;
    Values parts;
    std::map<std::string, Asset> assets;
    Turnover volume;
};
struct Instrument {
    std::string symbol, currency;
};
using Instruments = std::map<std::string, Instrument>;

constexpr std::array keys = {"stock_price",      "stock_fx",      "cash_fx",   "fx_execution",
                             "dividend",         "accrual",       "interest",  "tax",
                             "stock_commission", "fx_commission", "other_fee", "fee_refund",
                             "rounding"};

Real lookup(const Values &v, const std::string &k) {
    auto it = v.find(k);
    return it == v.end() ? 0 : it->second;
}
Entry attribute(const Day &prev, Day &d, const Instruments &ins) {
    Entry a;
    a.date = d.date;
    a.opening = prev.nav;
    a.nav = d.nav;
    a.flow = d.flow;
    a.twr = d.twr;
    a.pnl = d.nav - prev.nav - d.flow;
    auto &parts = a.parts;
    auto &cost = a.volume;
    require(!d.cash.empty() && d.shares.size() == d.marks.size(),
            "Incomplete daily Flex balances or marks");
    Real closing = d.accrual;
    for (const auto &[c, value] : d.cash)
        closing += value * d.rate(c);
    auto qty = prev.shares;
    auto cash = prev.cash;
    // Translate opening balances first. Assign the price/currency cross term to price
    // using the closing rate for both local price moves and intraday executions.
    for (const auto &[c, balance] : prev.cash)
        if (balance != 0)
            parts["cash_fx"] += balance * (d.rate(c) - prev.rate(c));
    for (const auto &[id, v] : prev.stock) {
        auto &c = ins.at(id).currency;
        a.assets[id].fx += v * (d.rate(c) - prev.rate(c));
        a.assets[id].price -= v * d.rate(c);
    }
    for (const auto &[id, n] : d.shares) {
        require(n > 0 && d.marks.contains(id), "Missing Flex closing mark");
        auto price = d.marks.at(id);
        // Same per-position cent rounding as the statement importer.
        Real value = prorate(product(n, price), 100, scale) / 100.L;
        d.stock[id] = value;
        auto usd = value * d.rate(ins.at(id).currency);
        a.assets[id].price += usd;
        closing += usd;
    }
    for (auto t : d.trades) {
        auto id = str(*t, "instrument"), c = str(*t, "currency");
        require(ins.at(id).currency == c && d.cash.contains(c), "Invalid Flex trade currency");
        auto n = dec(*t, "quantity");
        auto local_gross = product(n, dec(*t, "price"));
        auto gross = static_cast<Real>(local_gross) / scale;
        auto fee = local(*t, "fee"), rate = d.rate(c);
        require(n != 0 && fee >= 0 && dec(*t, "price") > 0, "Invalid Flex execution");
        qty[id] = add(qty[id], n);
        cash[c] -= gross + fee;
        auto &asset = a.assets[id];
        asset.price -= gross * rate;
        asset.fees += fee * rate;
        ++asset.executions;
        auto value = std::abs(gross) * rate;
        size_t band = 0;
        while (band < thresholds.size() && value >= thresholds[band])
            ++band;
        auto &bucket = cost.bands[band];
        ++bucket.count;
        bucket.fees += fee * rate;
        bucket.gross += value;
        if (local_gross != 0 &&
            static_cast<__int128>(dec(*t, "fee")) * 100 >= std::abs(local_gross))
            ++bucket.large_fee_count;
        if (n > 0) {
            ++cost.buys;
            cost.bought += gross * rate;
            asset.bought += gross * rate;
            cost.buy_fees += fee * rate;
        } else {
            ++cost.sells;
            cost.sold -= gross * rate;
            asset.sold -= gross * rate;
            cost.sell_fees += fee * rate;
        }
    }
    for (const auto &[id, v] : a.assets) {
        require(qty[id] == (d.shares.contains(id) ? d.shares.at(id) : 0),
                "Position changes disagree with executions");
        parts["stock_price"] += v.price;
        parts["stock_fx"] += v.fx;
        parts["stock_commission"] -= v.fees;
    }
    std::map<std::string, Rows> transfers;
    for (auto f : d.flows) {
        auto c = str(*f, "currency"), kind = str(*f, "kind");
        require(d.cash.contains(c), "Missing Flex currency balance");
        auto n = local(*f, "amount"), usd = n * d.rate(c);
        cash[c] += n;
        if (kind == "deposit" || kind == "withdrawal")
            a.external += usd;
        else if (kind == "fx_transfer") {
            transfers[str(*f, "transfer_id")].push_back(f);
            parts["fx_execution"] += usd;
        } else if (kind == "fee") {
            if (str(*f, "id").starts_with("ibkr-fxfee:")) {
                cost.fx_fees -= usd;
                parts["fx_commission"] += usd;
            } else
                parts["other_fee"] += usd;
        } else {
            require(kind == "fee_refund" || kind == "tax" || kind == "dividend" ||
                        kind == "interest",
                    "Unknown Flex cash event");
            parts[kind] += usd;
        }
    }
    for (const auto &[key, rows] : transfers) {
        require(rows.size() == 2 && str(*rows[0], "currency") != str(*rows[1], "currency") &&
                    (dec(*rows[0], "amount") > 0) != (dec(*rows[1], "amount") > 0),
                "Unpaired currency conversion");
        int bases = 0;
        for (auto f : rows) {
            auto id = str(*f, "id");
            require(id == key + ":base" || id == key + ":quote", "Invalid conversion leg");
            if (id == key + ":base") {
                ++bases;
                cost.fx += std::abs(local(*f, "amount")) * d.rate(str(*f, "currency"));
            }
        }
        require(bases == 1, "Duplicate FX leg");
        ++cost.conversions;
    }
    for (const auto &[c, v] : d.cash)
        require(std::abs(v - cash[c]) < tolerance, "Cash activity does not reconcile");
    for (const auto &[c, v] : cash)
        require(d.cash.contains(c) || v == 0, "Unreported cash exposure");
    require(std::abs(a.external - d.flow) < tolerance && std::abs(closing - d.nav) < tolerance,
            "Cash flows or closing equity do not reconcile");
    parts["accrual"] = d.accrual - prev.accrual;
    Real sum = 0;
    for (const auto &[_, v] : parts)
        sum += v;
    parts["rounding"] = a.pnl - sum;
    require(std::abs(parts.at("rounding")) < tolerance && prev.nav + d.flow > 0 &&
                std::abs(a.pnl / (prev.nav + d.flow) - d.twr) < 0.0001L,
            "Daily attribution does not reconcile");
    return a;
}
json bps(Real fee, Real turnover) {
    return turnover > 0 ? json(fee * 10000 / turnover) : json(nullptr);
}
json cost_summary(const Turnover &v, const Values &parts) {
    auto gross = v.bought + v.sold, fees = v.buy_fees + v.sell_fees;
    auto bands = json::array();
    int high = 0;
    for (size_t i = 0; i < v.bands.size(); ++i) {
        const auto &b = v.bands[i];
        high += b.large_fee_count;
        bands.push_back({{"from", i ? thresholds[i - 1] : 0},
                         {"until", i == thresholds.size() ? json(nullptr) : json(thresholds[i])},
                         {"count", b.count},
                         {"gross", b.gross},
                         {"fees", b.fees},
                         {"bps", bps(b.fees, b.gross)},
                         {"at_least_100bps", b.large_fee_count}});
    }
    return {
        {"size_bands", std::move(bands)},
        {"at_least_100bps", high},
        {"buys", v.buys},
        {"sells", v.sells},
        {"conversions", v.conversions},
        {"buy_value", v.bought},
        {"sell_value", v.sold},
        {"stock_value", gross},
        {"fx_value", v.fx},
        {"stock_fees", fees},
        {"fx_fees", v.fx_fees},
        {"buy_fees", v.buy_fees},
        {"sell_fees", v.sell_fees},
        {"buy_bps", bps(v.buy_fees, v.bought)},
        {"sell_bps", bps(v.sell_fees, v.sold)},
        {"stock_bps", bps(fees, gross)},
        {"fx_bps", bps(v.fx_fees, v.fx)},
        {"commissions", fees + v.fx_fees},
        {"other_fees", -lookup(parts, "other_fee")},
        {"refunds", lookup(parts, "fee_refund")},
        {"net_fees", fees + v.fx_fees - lookup(parts, "other_fee") - lookup(parts, "fee_refund")},
        {"withholding", -lookup(parts, "tax")}};
}
json interval(const std::vector<Entry> &series, const Instruments &ins, size_t first, size_t last,
              const std::string &name) {
    auto &begin = series.at(first), &end = series.at(last);
    std::string anchor = first ? series.at(first - 1).date : begin.date;
    DatedFlows flows;
    if (first)
        flows[anchor] -= begin.opening;
    Real factor = 1, capital = 0, total = 0, total_pp = 0, worst = 0;
    Values pnl, contributions, by_month;
    std::map<std::string, Asset> assets;
    std::map<std::string, Turnover> monthly;
    Turnover volume;
    std::string worst_day;
    for (size_t i = first; i <= last; ++i) {
        const auto &a = series[i];
        if (a.flow != 0)
            flows[a.date] -= a.flow;
        capital += a.flow;
        auto month = a.date.substr(0, 7);
        // Link each day's contributions using wealth accumulated through yesterday.
        // Sum of linked contributions equals the compounded daily account return.
        for (auto &[key, v] : a.parts) {
            pnl[key] += v;
            contributions[key] += factor * v / (a.opening + a.flow);
        }
        for (const auto &[id, v] : a.assets)
            assets[id].append(v);
        factor *= 1 + a.twr;
        volume.append(a.volume);
        monthly[month].append(a.volume);
        by_month[month] += a.pnl;
        if (std::abs(lookup(a.parts, "rounding")) > worst) {
            worst = std::abs(a.parts.at("rounding"));
            worst_day = a.date;
        }
    }
    flows[end.date] += end.nav;
    auto money = xirr(flows);
    auto elapsed = days(anchor, end.date);
    bool short_window = elapsed < 365;
    json annual = nullptr;
    if (!short_window && factor >= 0)
        annual = std::pow(factor, 365.L / elapsed) - 1;
    auto profit = end.nav - begin.opening - capital;
    json rows = json::array(), by_stock = json::array(), months = json::array(),
         payments = json::array();
    for (auto key : keys) {
        rows.push_back({{"key", key}, {"pnl", pnl[key]}, {"contribution", contributions[key]}});
        total += pnl[key];
        total_pp += contributions[key];
    }
    for (const auto &[id, x] : assets) {
        auto &instrument = ins.at(id);
        auto traded = x.bought + x.sold;
        by_stock.push_back({{"symbol", instrument.symbol},
                            {"currency", instrument.currency},
                            {"executions", x.executions},
                            {"bought", x.bought},
                            {"sold", x.sold},
                            {"gross", traded},
                            {"price", x.price},
                            {"fx", x.fx},
                            {"fees", x.fees},
                            {"bps", bps(x.fees, traded)},
                            {"net", x.price + x.fx - x.fees}});
    }
    std::sort(by_stock.begin(), by_stock.end(), [](const auto &a, const auto &b) {
        auto x = std::abs(read(a, "net")), y = std::abs(read(b, "net"));
        return x == y ? a.at("symbol") < b.at("symbol") : x > y;
    });
    for (const auto &[m, v] : monthly)
        months.push_back({{"month", m},
                          {"stock_count", v.buys + v.sells},
                          {"fx_count", v.conversions},
                          {"gross", v.bought + v.sold},
                          {"stock_fees", v.buy_fees + v.sell_fees},
                          {"fx_fees", v.fx_fees},
                          {"pnl", by_month[m]},
                          {"stock_bps", bps(v.buy_fees + v.sell_fees, v.bought + v.sold)}});
    for (const auto &[day, v] : flows)
        payments.push_back({{"date", day}, {"amount", v}});
    require(std::abs(total - profit) < tolerance && std::abs(total_pp - (factor - 1)) < .0001L,
            "Period attribution does not reconcile");
    auto costs = cost_summary(volume, pnl);
    auto commissions = read(costs, "commissions");
    return {{"label", name},
            {"start", begin.date},
            {"end", end.date},
            {"anchor", anchor},
            {"elapsed_days", elapsed},
            {"observations", last - first + 1},
            {"short_window", short_window},
            {"opening", begin.opening},
            {"closing", end.nav},
            {"net_flow", capital},
            {"profit", profit},
            {"pre_commission_profit", profit + commissions},
            {"xirr", money},
            {"twr", factor - 1},
            {"annualized_twr", annual},
            {"payments", std::move(payments)},
            {"attribution", std::move(rows)},
            {"costs", std::move(costs)},
            {"assets", std::move(by_stock)},
            {"months", std::move(months)},
            {"max_residual", worst},
            {"max_residual_date", worst_day},
            {"pnl_gap", profit - total},
            {"return_gap", factor - 1 - total_pp}};
}
} // namespace
json investment_analysis(const json &ledger, const json &receipt, const std::string &as_of) {
    date(as_of);
    require(str(receipt, "source") == "IBKR Flex history", "Expected daily Flex history");
    auto owner = str(receipt, "account");
    auto &doc = receipt.at("document"), &summary = doc.at("summary");
    require(str(receipt, "date") == str(summary, "to"), "Invalid receipt end");
    std::map<std::string, Day> calendar;
    Instruments ins;
    for (auto &row : ledger.at("instruments"))
        ins[str(row, "id")] = {str(row, "symbol"), str(row, "currency")};
    const auto &daily = doc.at("daily");
    require(daily.is_array() && !daily.empty(), "No Flex statement observations");
    for (auto &row : daily) {
        auto key = str(row, "date");
        if (key > as_of)
            break;
        date(key);
        if (calendar.empty())
            require(key == str(summary, "from"), "Missing initial statement");
        else
            require(key > calendar.rbegin()->first, "Invalid statement order");
        auto &d = calendar[key];
        d.date = key;
        d.nav = read(row, "reported_nav");
        d.flow = read(row, "flow");
        d.accrual = read(row, "accrual");
        d.twr = read(row, "reported_return");
        require(d.nav >= 0 && d.twr >= -1, "Invalid Flex statement return or NAV");
    }
    if (calendar.empty())
        return json::object();
    const auto until = calendar.rbegin()->first;
    if (as_of >= str(summary, "to"))
        require(until == str(summary, "to") && calendar.size() == summary.at("days"),
                "Incomplete Flex receipt");
    index_ledger(calendar, ledger, owner, until);
    std::vector<Entry> series;
    json daily_rows = json::array();
    Day opening;
    const Day *prior = &opening;
    for (auto &[_, d] : calendar) {
        auto &a = series.emplace_back(attribute(*prior, d, ins));
        for (auto key : keys)
            a.parts.try_emplace(key, 0);
        daily_rows.push_back({{"date", a.date},
                              {"pnl", a.pnl},
                              {"parts", a.parts},
                              {"nav", a.nav},
                              {"flow", a.flow},
                              {"return", a.twr}});
        prior = &d;
    }
    json windows = json::array();
    windows.push_back(interval(series, ins, 0, series.size() - 1, "ALL"));
    for (size_t i = 0; i < series.size();) {
        auto year = series[i].date.substr(0, 4);
        size_t j = i;
        while (j + 1 < series.size() && series[j + 1].date.starts_with(year))
            ++j;
        if (i > 0 || j + 1 < series.size())
            windows.push_back(interval(series, ins, i, j, year));
        i = j + 1;
    }
    for (int n : {1, 3, 5, 10}) {
        auto cut = anniversary(until, -n);
        auto after = calendar.upper_bound(cut);
        if (after == calendar.end() || after == calendar.begin() ||
            days(std::prev(after)->first, cut) > 7)
            continue;
        windows.push_back(interval(series, ins,
                                   static_cast<size_t>(std::distance(calendar.begin(), after)),
                                   series.size() - 1, std::to_string(n) + "Y"));
    }
    return {{"as_of", as_of},
            {"through", until},
            {"currency", "USD"},
            {"periods", std::move(windows)},
            {"daily", std::move(daily_rows)}};
}
} // namespace reach
