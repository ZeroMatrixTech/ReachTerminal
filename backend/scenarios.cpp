#include "drivers.hpp"
#include "flex_days.hpp"
namespace reach {
namespace {
using namespace flex_days;
void validate_change(const json &x, bool fx) {
    require(x.is_number() && x <= 1 && (fx ? x > -1 : x >= -1), "Invalid scenario shock");
}
void validate_map(const json &map, bool fx) {
    require(map.is_object() && map.size() <= 128, "Invalid scenario list");
    for (auto &[key, v] : map.items()) {
        require(!key.empty() && key.size() <= 128 && (!fx || key != "USD"), "Invalid shock target");
        validate_change(v, fx);
    }
}
} // namespace
DriverOptions driver_options(const json &o) {
    require(o.is_object(), "Expected driver parameters");
    for (auto &[k, _] : o.items())
        require(k == "period" || k == "equity_pct" || k == "scenario", "Invalid driver parameter");
    DriverOptions settings;
    settings.period = o.value("period", "ALL");
    require(std::regex_match(settings.period, std::regex("ALL|[0-9]{4}|(1|3|5|10)Y")),
            "Invalid driver period");
    if (o.contains("equity_pct")) {
        auto &v = o.at("equity_pct");
        require(v.is_number_integer() && v >= 0 && v <= 100,
                "Policy stock weight must be 0 to 100");
        settings.equity_pct = v.get<int>();
    }
    settings.shock = o.value("scenario", json::object());
    require(settings.shock.is_object(), "Expected a scenario object");
    for (auto &[k, val] : settings.shock.items()) {
        require(k == "equity" || k == "fx" || k == "sectors" || k == "currencies" ||
                    k == "instruments",
                "Unknown scenario input");
        if (k == "equity" || k == "fx")
            validate_change(val, k == "fx");
        else
            validate_map(val, k == "currencies");
    }
    return settings;
}
namespace drivers {
json stress_view(const json &positions, Real nav, Real accrual, const json &shock,
                 const json &market_drop) {
    std::set<std::string> sectors, ccy, ids;
    Real starting = accrual;
    for (auto &p : positions) {
        starting += read(p, "value");
        if (p.at("kind") == "stock") {
            sectors.insert(str(p, "sector"));
            ids.insert(str(p, "id"));
        }
        if (p.at("currency") != "USD")
            ccy.insert(str(p, "currency"));
    }
    require(std::abs(starting - nav) < tolerance, "Stress holdings do not match NAV");
    auto verify = [&](const char *name, const auto &targets) {
        if (shock.contains(name))
            for (auto &[key, _] : shock.at(name).items())
                require(targets.contains(key), "Choose a target held on the analysis date");
    };
    verify("sectors", sectors);
    verify("currencies", ccy);
    verify("instruments", ids);
    json scenarios = json::array();
    auto calculate = [&](std::string code, const json &spec) {
        const auto industries = spec.value("sectors", json::object()),
                   currencies = spec.value("currencies", json::object()),
                   symbols = spec.value("instruments", json::object());
        json rows = json::array();
        Real equity = 0, fx = 0, cross = 0, after = accrual;
        for (auto &p : positions) {
            auto c = str(p, "currency");
            Real px = 0, f = c == "USD" ? 0 : currencies.value(c, spec.value("fx", 0.L));
            if (p.at("kind") == "stock") {
                // Single-name / industry overrides replace broader price shocks.
                px = symbols.value(str(p, "id"),
                                   industries.value(str(p, "sector"), spec.value("equity", 0.L)));
            }
            auto row = p;
            Real v = read(p, "value"), new_value = v * (1 + px) * (1 + f);
            row.update({{"price_shock", px},
                        {"fx_shock", f},
                        {"price", v * px},
                        {"fx", v * f},
                        {"cross", v * px * f},
                        {"after", new_value},
                        {"change", new_value - v}});
            equity += v * px;
            fx += v * f;
            cross += v * px * f;
            after += new_value;
            rows.push_back(std::move(row));
        }
        auto pnl = equity + fx + cross;
        require(std::abs(after - starting - pnl) < tolerance,
                "Scenario contributions do not reconcile");
        scenarios.push_back({{"code", code},
                             {"input", spec},
                             {"price", equity},
                             {"fx", fx},
                             {"cross", cross},
                             {"pnl", pnl},
                             {"after", nav + pnl},
                             {"change", nav > 0 ? json(pnl / nav) : json(nullptr)},
                             {"rows", std::move(rows)}});
    };
    calculate("equity_down", {{"equity", -.2}});
    calculate("fx_down", {{"fx", -.1}});
    calculate("combined", {{"equity", -.2}, {"fx", -.1}});
    if (!market_drop.is_null())
        calculate("sector_replay", market_drop);
    calculate("custom", shock.empty() ? json{{"equity", -.1}, {"fx", -.05}} : shock);
    return {{"nav", nav},
            {"accrual", accrual},
            {"gap", nav - starting},
            {"sectors", sectors},
            {"currencies", ccy},
            {"instruments", ids},
            {"positions", positions},
            {"scenarios", std::move(scenarios)}};
}
} // namespace drivers
} // namespace reach
