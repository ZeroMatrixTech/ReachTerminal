#include "budget.hpp"
#include "flex_days.hpp"

namespace reach::budget {
namespace {
using flex_days::read;
void fields(const json &obj, const std::set<std::string> &keys) {
    require(obj.is_object(), "Expected scenario object");
    for (auto &[key, _] : obj.items())
        require(keys.contains(key), "Unexpected scenario field");
}
struct Leg {
    json args, unit;
    std::string id, symbol;
    double spot = 0, units = 0;
};
struct Assumption {
    Real elv = 0, initial = 0, maintenance = 0, extra_initial = 0, extra_maintenance = 0;
    bool enabled = false;
};
json revalue(const std::vector<Leg> &options, const Assumption &margin, Real nav, Real stocks,
             Real foreign, Real collateral_fraction, const std::string &label, double move,
             double fx, double dv, double dr, int days, double uplift) {
    Real stock_pl = stocks * move, fx_pl = foreign * fx, option_pl = 0, debit = 0, approx = 0;
    Real recognized = 0;
    json legs = json::array();
    for (auto &leg : options) {
        auto instrument = leg.args;
        instrument["spot"] = leg.spot * (1 + move);
        double t = (instrument.at("days").get<int>() - days) / 365.;
        require(t >= 0, "Stress horizon beyond option expiry");
        instrument["years"] = t;
        if (t > 0) {
            instrument["volatility"] = read(instrument, "volatility") + dv;
            instrument["rate"] = read(instrument, "rate") + dr;
        }
        auto shocked = european_option(instrument);
        auto &base = leg.unit;
        auto units = leg.units;
        Real premium = units * read(base, "price"), amount = units * read(shocked, "price");
        Real ds = leg.spot * move;
        Real dg = units * (read(base, "delta") * ds + read(base, "gamma") * ds * ds / 2);
        Real v = units * read(base, "vega_1pp") * dv * 100;
        Real theta = units * read(base, "theta_day") * days;
        Real rho = units * read(base, "rho_1pp") * dr * 100;
        debit += premium;
        // A collateral haircut must never reduce a short liability.
        recognized += amount < 0 ? amount : amount * collateral_fraction;
        option_pl += amount - premium;
        approx += dg + v + theta + rho;
        legs.push_back(
            {{"id", leg.id},
             {"symbol", leg.symbol},
             {"mark", read(base, "price")},
             {"shocked_mark", read(shocked, "price")},
             {"expired", t == 0},
             {"premium", premium},
             {"pnl", amount - premium},
             {"delta", units * read(base, "delta")},
             {"gamma", units * read(base, "gamma")},
             {"delta_gamma_pl", dg},
             {"vega_1pp", units * read(base, "vega_1pp")},
             {"theta_day", units * read(base, "theta_day")},
             {"rho_1pp", units * read(base, "rho_1pp")},
             {"vega_pl", v},
             {"theta_pl", theta},
             {"rho_pl", rho},
             {"delta_after", t == 0 ? json(nullptr) : json(units * read(shocked, "delta"))},
             {"gamma_after", t == 0 ? json(nullptr) : json(units * read(shocked, "gamma"))}});
    }
    Real total = stock_pl + fx_pl + option_pl;
    require(std::isfinite(total) && std::isfinite(approx), "Option valuation error");
    json funding = nullptr;
    if (margin.enabled) {
        // Cash pays the premium. Fraction of the option value recognized as
        // collateral is an explicit assumption, independent of NAV accounting.
        Real elv = margin.elv + stock_pl + fx_pl - debit + recognized;
        Real initial = (margin.initial + margin.extra_initial) * (1 + uplift);
        Real maintenance = (margin.maintenance + margin.extra_maintenance) * (1 + uplift);
        funding = {{"equity_loan", elv},
                   {"recognized_option_value", recognized},
                   {"initial", initial},
                   {"maintenance", maintenance},
                   {"available", elv - initial},
                   {"excess", elv - maintenance},
                   {"shortfall", std::max(0.L, maintenance - elv)},
                   {"initial_shortfall", std::max(0.L, initial - elv)}};
    }
    return {{"code", label},
            {"equity", move},
            {"fx", fx},
            {"vol_shift", dv},
            {"rate_shift", dr},
            {"days", days},
            {"margin_change", uplift},
            {"stock_pnl", stock_pl},
            {"fx_pnl", fx_pl},
            {"option_pnl", option_pl},
            {"approximation", approx},
            {"residual", option_pl - approx},
            {"premium", debit},
            {"pnl", total},
            {"after", nav + total},
            {"change", nav > 0 ? json(total / nav) : json(nullptr)},
            {"margin", funding},
            {"legs", std::move(legs)}};
}
} // namespace
json joint_stress(const json &stress, const json &input) {
    fields(input, {"options", "margin", "shock"});
    auto spec = input.value("shock", json::object());
    fields(spec, {"equity", "fx", "vol_shift", "rate_shift", "days", "margin_change"});
    auto shock = [&](const char *k, double fallback, double lo, double hi) {
        return spec.contains(k) ? model_number(spec, k, lo, hi) : fallback;
    };
    auto ds = shock("equity", -.20, -.99, 1), fx = shock("fx", -.10, -.99, 1);
    auto dv = shock("vol_shift", .10, -4.9, 4.9), dr = shock("rate_shift", 0, -.5, .5);
    int horizon = static_cast<int>(shock("days", 0, 0, 3650));
    require(!spec.contains("days") || spec.at("days").is_number_integer(),
            "Expected integer scenario days");
    auto uplift = shock("margin_change", .25, -1, 10);
    Real nav = read(stress, "nav"), stocks = 0, foreign = 0, exposed = 0, cash = 0;
    json underlyings = json::array();
    std::map<std::string, json> marks;
    for (auto &p : stress.at("positions")) {
        Real v = read(p, "value");
        if (p.at("kind") == "stock") {
            stocks += v;
            if (p.at("currency") == "USD") {
                underlyings.push_back(p);
                marks[str(p, "id")] = p;
            }
        }
        if (p.at("currency") != "USD") {
            foreign += v;
            if (p.at("kind") == "stock")
                exposed += v;
        } else if (p.at("kind") == "cash")
            cash += v;
    }
    auto list = input.value("options", json::array());
    require(list.is_array() && list.size() <= 64, "Expected up to 64 hypothetical option legs");
    std::vector<Leg> options;
    Real delta = 0, convexity = 0, vega = 0, theta = 0, rho = 0;
    bool shorts = false;
    for (auto &opt : list) {
        fields(opt, {"underlying", "right", "strike", "contracts", "multiplier", "days",
                     "volatility", "rate", "yield"});
        auto id = str(opt, "underlying");
        require(marks.contains(id), "Select a USD holding at the requested close");
        auto &p = marks.at(id);
        auto n = model_number(opt, "contracts", -100000, 100000);
        auto mult = model_number(opt, "multiplier", 1, 100000);
        auto dte = model_number(opt, "days", 1, 7300);
        require(n != 0 && opt.at("contracts").is_number_integer() &&
                    opt.at("multiplier").is_number_integer() && opt.at("days").is_number_integer(),
                "Expected nonzero whole contracts and integer terms");
        shorts |= n < 0;
        double s = p.at("spot").get<double>(), units = n * mult;
        auto args = opt;
        args["spot"] = s;
        args["years"] = dte / 365.;
        auto unit = european_option(args);
        delta += units * s * read(unit, "delta");
        convexity += units * s * s * read(unit, "gamma") / 2;
        vega += units * read(unit, "vega_1pp");
        theta += units * read(unit, "theta_day");
        rho += units * read(unit, "rho_1pp");
        options.push_back({args, unit, id, str(p, "symbol"), s, units});
    }
    Assumption a;
    Real credit = 0;
    if (input.contains("margin")) {
        auto &m = input.at("margin");
        fields(m, {"equity_loan", "initial", "maintenance", "option_initial", "option_maintenance",
                   "collateral_fraction"});
        a.enabled = true;
        a.elv = model_number(m, "equity_loan", -1e14, 1e14);
        a.initial = model_number(m, "initial", 0, 1e14);
        a.maintenance = model_number(m, "maintenance", 0, 1e14);
        a.extra_initial = model_number(m, "option_initial", 0, 1e14);
        a.extra_maintenance = model_number(m, "option_maintenance", 0, 1e14);
        credit = model_number(m, "collateral_fraction", 0, 1);
        require(a.initial >= a.maintenance && a.extra_initial >= a.extra_maintenance,
                "Initial must cover maintenance in this scenario");
        require(!options.empty() || (a.extra_initial == 0 && a.extra_maintenance == 0),
                "Option requirements need a modeled option");
        require(!shorts || a.extra_maintenance > 0,
                "Provide explicit positive margin add-ons for short options");
    }
    auto run = [&](std::string code, double price, double currency, double vol, double rate,
                   int time, double change) {
        // Foreign shares get the multiplicative price/FX cross exactly once.
        return revalue(options, a, nav, stocks, foreign + exposed * price, credit, code, price,
                       currency, vol, rate, time, change);
    };
    json rows = json::array();
    rows.push_back(run("opening", 0, 0, 0, 0, 0, 0));
    rows.push_back(run("underlying", ds, fx, 0, 0, 0, 0));
    rows.push_back(run("repriced", ds, fx, dv, dr, horizon, 0));
    rows.push_back(run("combined", ds, fx, dv, dr, horizon, uplift));
    return {{"source", "flex_close"},
            {"option_source", options.empty() ? "none" : "hypothetical"},
            {"margin_source", a.enabled ? "manual" : "unavailable"},
            {"inputs", input},
            {"underlyings", underlyings},
            {"scenarios", std::move(rows)},
            {"usd_cash", cash},
            {"stock_delta_usd", stocks},
            {"option_delta_usd", delta},
            {"net_delta_usd", stocks + delta},
            {"gamma_half_usd", convexity},
            {"vega_1pp", vega},
            {"theta_day", theta},
            {"rho_1pp", rho}};
}
} // namespace reach::budget
