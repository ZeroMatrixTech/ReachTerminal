#pragma once
// Included by core.hpp. The original disclosures stay in research.history.
namespace reach {
using StatementRows = std::vector<std::pair<std::string, std::string>>;
inline const std::map<std::string, StatementRows> &statement_rows() {
    static const std::map<std::string, StatementRows> rows = {
        {"income",
         {{"revenue", "营业收入"},
          {"cost_of_revenue", "营业成本"},
          {"gross_profit", "毛利润"},
          {"research_development", "研发费用"},
          {"selling_general_admin", "销售与管理费用"},
          {"operating_income", "营业利润"},
          {"income_tax", "所得税费用 / 收益"},
          {"net_income", "净利润"},
          {"eps_diluted", "稀释每股收益"}}},
        {"balance",
         {{"cash", "现金及现金等价物"},
          {"receivables", "流动应收账款净额"},
          {"inventory", "存货净额"},
          {"current_assets", "流动资产"},
          {"ppe_net", "固定资产净额"},
          {"goodwill", "商誉"},
          {"assets", "资产总计"},
          {"payables", "流动应付账款"},
          {"debt_current", "一年内到期长期债务"},
          {"current_liabilities", "流动负债"},
          {"debt_noncurrent", "长期债务（非流动）"},
          {"liabilities", "负债合计"},
          {"retained_earnings", "留存收益 / 累计亏损"},
          {"equity", "股东权益"},
          {"shares", "流通在外普通股数"}}},
        {"cashflow",
         {{"operating_cashflow", "经营活动现金流净额"},
          {"share_based_compensation", "股份支付费用"},
          {"capex", "购建固定资产支出"},
          {"investing_cashflow", "投资活动现金流净额"},
          {"dividends_paid", "支付股利"},
          {"share_repurchases", "回购普通股支出"},
          {"financing_cashflow", "筹资活动现金流净额"}}}};
    return rows;
}
inline const std::set<std::string> &balance_concepts() {
    static const auto keys = [] {
        std::set<std::string> values;
        for (const auto &[key, _] : statement_rows().at("balance"))
            values.insert(key);
        return values;
    }();
    return keys;
}
inline json financial_statements(const json &facts, const std::string &currency,
                                 const std::string &asof) {
    using Period = std::pair<std::string, std::string>; // end,start
    using Key = std::tuple<std::string, std::string, std::string, std::string>;
    std::map<Key, const json *> winners;
    std::map<std::string, std::set<Period, std::greater<>>> periods;
    auto unit = [&](const std::string &key) -> std::string {
        if (key == "shares")
            return "shares";
        if (key == "eps_diluted")
            return currency + "/shares";
        return currency;
    };
    auto rank = [](const json &f) {
        return std::make_tuple(str(f, "filed"), -f.value("priority", 100), str(f, "id"));
    };
    std::set<std::string> recognized;
    for (const auto &[_, rows] : statement_rows())
        for (const auto &[key, label] : rows)
            recognized.insert(key);
    for (const auto &f : facts) {
        if (str(f, "filed") > asof)
            continue;
        auto key = str(f, "concept"), kind = str(f, "period_kind");
        if (!recognized.contains(key) || str(f, "unit") != unit(key))
            continue;
        if (balance_concepts().contains(key) ? kind != "instant"
                                             : (kind != "annual" && kind != "quarter"))
            continue;
        auto end = str(f, "period_end"), start = f.value("period_start", "");
        auto &winner = winners[{key, kind, start, end}];
        if (!winner || rank(f) > rank(*winner))
            winner = &f;
        periods[kind].emplace(end, start);
    }
    json output = json::object();
    for (std::string kind : {"annual", "quarter", "instant"}) {
        json cols = json::array(), sheets = json::object();
        for (const auto &[end, start] : periods[kind])
            cols.push_back({{"start", start}, {"end", end}});
        for (const auto &[sheet, rows] : statement_rows()) {
            if (kind == "instant" && sheet != "balance")
                continue;
            auto &target = sheets[sheet] = json::array();
            for (const auto &[key, label] : rows) {
                json cells = json::array();
                for (const auto &[end, start] : periods[kind]) {
                    bool instant = sheet == "balance";
                    auto it =
                        winners.find({key, instant ? "instant" : kind, instant ? "" : start, end});
                    if (it == winners.end()) {
                        cells.push_back(nullptr);
                        continue;
                    }
                    const auto &f = *it->second;
                    cells.push_back({{"id", f.at("id")},
                                     {"value", f.at("value")},
                                     {"filed", f.at("filed")},
                                     {"accession", f.at("accession")},
                                     {"form", f.value("form", json(nullptr))},
                                     {"source", f.at("source")},
                                     {"source_url", f.at("source_url")},
                                     {"tag", f.at("tag")}});
                }
                target.push_back({{"concept", key},
                                  {"label", label},
                                  {"unit", unit(key)},
                                  {"cells", std::move(cells)}});
            }
        }
        output[kind] = {{"periods", std::move(cols)}, {"sheets", std::move(sheets)}};
    }
    return output;
}
} // namespace reach
