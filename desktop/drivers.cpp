#include "window.hpp"
namespace {
using Rows = std::vector<std::vector<std::string>>;
using Doc = std::shared_ptr<const json>;
using Options = std::vector<std::pair<std::string, std::string>>;
std::string fmt(double x, int n = 3) {
    std::ostringstream s;
    s << std::fixed << std::setprecision(n) << x;
    return s.str();
}
std::string pp(const json &v) {
    return v.is_number() ? fmt(plotNumber(v) * 100) : "—";
}
std::string sector(std::string key) {
    static const std::map<std::string, std::string> names = {{"Information Technology", "信息技术"},
                                                             {"Communication Services", "通信服务"},
                                                             {"Health Care", "医疗保健"},
                                                             {"Financials", "金融"},
                                                             {"Real Estate", "房地产"},
                                                             {"Consumer Discretionary", "可选消费"},
                                                             {"Consumer Staples", "必需消费"},
                                                             {"Industrials", "工业"},
                                                             {"Materials", "原材料"},
                                                             {"Energy", "能源"},
                                                             {"Utilities", "公用事业"},
                                                             {"cash", "现金及应计"}};
    return names.contains(key) ? names.at(key) : key;
}
std::string scenario(std::string key) {
    static const std::map<std::string, std::string> names = {{"equity_down", "股票 −20%"},
                                                             {"fx_down", "外币 −10%"},
                                                             {"combined", "联合下跌"},
                                                             {"custom", "自定义"},
                                                             {"sector_replay", "行业历史重放"}};
    return names.at(key);
}
void grid(GtkWidget *p, const std::vector<std::string> &titles, const Rows &rows, int height,
          int start = 1) {
    auto tree = table(p, titles, rows, height);
    for (int i = 0; i < int(titles.size()); ++i) {
        auto col = gtk_tree_view_get_column(GTK_TREE_VIEW(tree), i);
        gtk_tree_view_column_set_expand(col, true);
        if (i < start)
            continue;
        gtk_tree_view_column_set_alignment(col, 1);
        auto cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(col));
        for (auto c = cells; c; c = c->next)
            g_object_set(c->data, "xalign", 1.f, nullptr);
        g_list_free(cells);
    }
}
std::string issue(std::string why) {
    if (why == "short_sample")
        return "需要至少 30 个共同观测日";
    if (why == "rank_deficient")
        return "因子无法独立估计";
    if (why == "flat_response")
        return "样本内没有可解释的超额收益波动";
    if (why == "index_gap")
        return "区间内存在行业或全球指数缺口，已停止链接";
    if (why == "missing_exit_close")
        return "缺少平仓日收盘价，请用原始 Flex 文件重建分类索引";
    if (why == "no_opening_nav")
        return "期初净资产为零，无法计算权重";
    if (why.starts_with("benchmark_"))
        return "请在「基准与风险」更新全球全收益指数";
    if (why == "no_common_days" || why == "no_common_closes" || why == "before_series")
        return "该期间没有足够的共同观测";
    return "本机参考数据未就绪，请运行 driver_references.py 后刷新";
}
void waterfall(GtkWidget *page, const json &doc) {
    const auto &b = doc.at("brinson");
    if (b.at("issue") != "") {
        add(page, label(issue(field(b, "issue")), "connection"));
        return;
    }
    auto &v = b.at("bridge");
    auto line = box(true, 8);
    add(page, line);
    gtk_box_set_homogeneous(GTK_BOX(line), true);
    auto left = box(false, 7), right = box(false, 7);
    add(line, left, true);
    add(line, right, true);
    add(left, label("全球全收益指数   " + percent(b.at("global")) + "      账户   " +
                        percent(b.at("portfolio")),
                    "section-title"));
    add(right, label("账户相对收益   " + pp(b.at("global_active")) + " 个百分点", "section-title"));
    auto list = [&](GtkWidget *col, const Options &items) {
        Rows rows;
        for (auto &[key, name] : items)
            rows.push_back({name, pp(v.at(key))});
        grid(col, {"相对收益来源", "贡献 pp"}, rows, 257);
    };
    list(left, {{"benchmark_income", "全球价格与全收益差"},
                {"cash_weight", "现金仓位相对满仓"},
                {"sector_tilt", "行业倾斜"},
                {"selection", "已分类股票的行业内价差"},
                {"unclassified", "ETF 与未分类标的价差"},
                {"trading", "交易时点与成交价"},
                {"flow_base", "出入金对股价收益分母的影响"}});
    list(right, {{"stock_fx", "证券汇率"},
                 {"cash_fx", "现金汇率"},
                 {"price_fx", "价格与汇率交叉"},
                 {"fx_execution", "换汇成交至收盘差"},
                 {"income", "股息、利息、税与应计"},
                 {"fees", "佣金与其他费用净额"},
                 {"rounding", "结单尾差"}});
    add(page, label(field(b, "anchor") + " 收盘至 " + field(b, "end") + " 收盘，" +
                        quantityText(b.at("count")) + " 个共同区间。全球价格指数 " +
                        percent(b.at("market")) + "。区间首尾分别排除 " +
                        quantityText(b.at("omitted_start")) + " / " +
                        quantityText(b.at("omitted_end")) + " 日。",
                    "muted"));
    add(page, label("左右两列合计为账户相对全球全收益指数的收益差。持仓按前一收盘固定，价格以期初汇"
                    "率折算。pp 表示百分点。",
                    "muted"));
    add(page, label("出金使每日收益分母变小时，汇率、费用与交易时点的影响会被放大。行业内价差仅描述"
                    "相对表现，不能单独证明选股能力。",
                    "connection"));
}
void brinson(GtkWidget *page, const json &b) {
    if (b.at("issue") != "") {
        add(page, label(issue(field(b, "issue")), "connection"));
        return;
    }
    auto &v = b.at("effects");
    double extra = 0;
    for (auto &x : b.at("extras"))
        extra += plotNumber(x);
    add(page, label("等权政策组合   " + percent(b.at("policy")) + "      相对收益   " +
                        pp(b.at("policy_active")) + " pp      配置   " + pp(v.at("allocation")) +
                        "      选股   " + pp(v.at("selection")) + "      交互   " +
                        pp(v.at("interaction")) + "      其他   " + fmt(extra * 100),
                    "section-title"));
    Rows rows;
    for (auto &s : b.at("sectors"))
        rows.push_back({sector(field(s, "sector")), field(s, "index"), percent(s.at("weight")),
                        percent(s.at("target")), pp(s.at("allocation")), pp(s.at("selection")),
                        pp(s.at("interaction")), pp(s.at("total"))});
    grid(page,
         {"行业", "参考指数", "平均期初权重", "政策权重", "配置 pp", "选股 pp", "交互 pp",
          "合计 pp"},
         rows, 312, 2);
    add(page, label("Brinson–Fachler 三项分解。股票部分每日等权分配至 11 "
                    "个行业价格指数，现金按零收益。该假设政策组合的权重与全球指数官方权重不同。",
                    "muted"));
    add(page, label("选股使用政策权重。选股与交互之和反映实际权重下的行业内价格差。其他项包含交易时"
                    "点、资金、汇率、收入、费用和未分类价差。",
                    "muted"));
}
void influence(GtkWidget *page, const json &b) {
    if (b.at("issue") != "") {
        add(page, label(issue(field(b, "issue")), "connection"));
        return;
    }
    auto &s = b.at("sensitivity");
    if (s.is_null()) {
        add(page, label("至少需要两个收益有差异的共同区间。", "muted"));
        return;
    }
    add(page, label("偏离均值最大的账户日    " + field(s, "excluded") + "      当日收益   " +
                        percent(s.at("day_return")) + "      净出入金 / 期初净值   " +
                        percent(s.at("net_flow_pct")),
                    "section-title"));
    Rows rows;
    auto compare = [&](const char *name, const json &a, const json &c) {
        rows.push_back({name, pp(a), pp(c), pp(plotNumber(c) - plotNumber(a))});
    };
    compare("账户复合收益 %", b.at("portfolio"), s.at("portfolio"));
    compare("全球全收益指数 %", b.at("global"), s.at("global"));
    compare("政策组合 %", b.at("policy"), s.at("policy"));
    compare("相对政策组合 pp", b.at("policy_active"), s.at("policy_active"));
    auto &a = b.at("effects"), &c = s.at("effects");
    compare("配置 pp", a.at("allocation"), c.at("allocation"));
    compare("选股 pp", a.at("selection"), c.at("selection"));
    compare("交互 pp", a.at("interaction"), c.at("interaction"));
    compare("实际权重下的行业内价差 pp",
            plotNumber(a.at("selection")) + plotNumber(a.at("interaction")),
            plotNumber(c.at("selection")) + plotNumber(c.at("interaction")));
    for (auto &[key, name] :
         Options{{"fees", "佣金与其他费用净额 pp"}, {"flow_base", "出入金对股价收益分母的影响 pp"}})
        compare(name.c_str(), b.at("extras").at(key), s.at("extras").at(key));
    grid(page, {"共同区间对照", "全部", "去掉该日", "变化 pp"}, rows, 314);
    add(page, label("在同一组日期中去掉一天，账户和两条基准都重新复合。其余日期仍采用实际仓位和资金"
                    "流。各贡献均相对政策组合。",
                    "muted"));
    add(page, label("这项对照用于检查单日影响。保留了其他日期的费用和退款，无法模拟没有该笔出入金时"
                    "的实际收益。",
                    "connection"));
}
void factors(GtkWidget *page, Doc doc, bool test) {
    auto &f = doc->at("factors");
    if (f.at("issue") != "") {
        add(page, label(issue(field(f, "issue")), "connection"));
        return;
    }
    auto bar = box(true);
    add(page, bar);
    auto pick = combo({{"account", "账户超额收益"},
                       {"sensitivity", "剔除最大冲击日"},
                       {"stocks", "期初股票 · 本币价格"}});
    add(bar, pick);
    add(bar, label("发达市场五因子 + 动量    ·    未覆盖 " + quantityText(f.at("missing")) +
                       " 个结单日    ·    对照剔除 " + field(f, "excluded"),
                   "muted"));
    auto area = box(false, 9);
    add(page, area);
    auto draw = [doc, pick, area] {
        clear(area);
        auto &m = doc->at("factors").at(chosen(pick));
        auto span = field(m, "from") + "  →  " + field(m, "to") + "    ·    " +
                    quantityText(m.at("count")) + " 个有效日";
        if (m.at("issue") != "")
            add(area, label(span + "    ·    " + issue(field(m, "issue")), "connection"));
        else {
            add(area, label(span + "    ·    R²  " + percent(m.at("r2")) + "    ·    调整 R²  " +
                                percent(m.at("adjusted_r2")) + "    ·    残差年化波动  " +
                                percent(m.at("residual_vol")),
                            "section-title"));
            Rows rows;
            std::vector<std::string> names = {"截距 · 每日", "市场", "规模", "价值",
                                              "盈利",        "投资", "动量"};
            for (auto &v : m.at("coefficients")) {
                auto i = rows.size();
                rows.push_back(
                    {names.at(i), field(v, "factor"), fmt(plotNumber(v.at("beta")), i ? 4 : 6),
                     fmt(plotNumber(v.at("se")), i ? 4 : 6), field(v, "t"), pp(v.at("linked"))});
            }
            grid(area, {"驱动", "因子", "系数", "HC1 标准误", "t 值", "样本贡献 pp"}, rows, 255, 2);
            add(area,
                label("有效日复合收益 " + percent(m.at("return")) + "    ·    无风险收益贡献 " +
                          pp(m.at("rf")) + " pp    ·    残差贡献 " + pp(m.at("residual")) + " pp",
                      "muted"));
        }
        gtk_widget_show_all(area);
    };
    on(pick, "changed", draw);
    draw();
    if (test)
        for (int i : {1, 2, 0})
            gtk_combo_box_set_active(GTK_COMBO_BOX(pick), i);
    add(page, label("回归以共同日期为样本。期初股票口径剔除现金、汇率、费用与当日买卖，限有持仓且收"
                    "盘价齐全的日期。因子为美元序列。",
                    "muted"));
    add(page, label("系数描述样本敏感度。每日截距不是年化收益。标准误只调整异方差，无法消除短样本、"
                    "异常值或序列相关的影响。",
                    "muted"));
}

void scenarioEditor(GtkWidget *page, Doc doc, const json &input, std::function<void(json)> recalc,
                    bool trial) {
    const auto &s = doc->at("stress");
    auto &b = doc->at("brinson");
    Rows rows;
    for (auto &r : s.at("scenarios")) {
        auto name = scenario(field(r, "code"));
        if (r.at("code") == "sector_replay")
            name += " · " + field(b, "replay_date");
        rows.push_back({name, field(r, "price"), field(r, "fx"), field(r, "cross"), field(r, "pnl"),
                        percent(r.at("change")), field(r, "after")});
    }
    grid(page, {"情景", "价格 USD", "汇率 USD", "交叉 USD", "总损益 USD", "净值变化", "冲击后净值"},
         rows, 199);
    add(page, label("自定义冲击   /   %", "section-title"));
    auto top = box(true, 8);
    add(page, top);
    auto equity = number(100 * input.value("equity", -.1), -100, 100, 1);
    auto fx = number(100 * input.value("fx", -.05), -99, 100, 1);
    add(top, label("股票"));
    add(top, equity);
    add(top, label("非美元兑美元"));
    add(top, fx);
    Options opts{{"none", "无局部覆盖"}};
    for (auto &v : s.at("sectors"))
        opts.emplace_back("sectors/" + text(v), "行业 · " + sector(text(v)));
    for (auto &v : s.at("currencies"))
        opts.emplace_back("currencies/" + text(v), "外汇 · " + text(v));
    for (auto &v : s.at("positions"))
        if (v.at("kind") == "stock")
            opts.emplace_back("instruments/" + field(v, "id"), "个股 · " + field(v, "symbol"));
    auto target = combo(opts);
    auto change = number(-25, -100, 100, 1);
    for (auto &[key, vals] : input.items())
        if (vals.is_object())
            for (auto &[name, val] : vals.items()) {
                gtk_combo_box_set_active_id(GTK_COMBO_BOX(target), (key + "/" + name).c_str());
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(change), 100 * plotNumber(val));
            }
    add(top, target);
    add(top, change);
    auto sync = [target, change] {
        gtk_widget_set_sensitive(change, chosen(target) != "none");
        gtk_spin_button_set_range(GTK_SPIN_BUTTON(change),
                                  chosen(target).starts_with("currencies/") ? -99 : -100, 100);
    };
    on(target, "changed", sync);
    sync();
    auto apply = button("重新估值", [=] {
        json body = {{"equity", numeric(equity) / 100}, {"fx", numeric(fx) / 100}};
        auto pick = chosen(target);
        auto k = pick.find('/');
        if (k != std::string::npos)
            body[pick.substr(0, k)][pick.substr(k + 1)] = numeric(change) / 100;
        recalc(body);
    });
    add(top, apply);
    add(page, label("重估后在「冲击明细」检查贡献。局部百分比替换所选标的、行业或币种的一般冲击。外"
                    "汇按每单位外币的美元价值变动计算。",
                    "muted"));
    add(page, label("历史重放取区间内全球价格指数最差的一天，使用当天行业涨跌幅，未分类按大盘。保持"
                    "期末数量、汇率与应计项不变。",
                    "muted"));
    add(page,
        label("预设冲击只用于敏感性分析。现金可为负，衍生品、强平、流动性与追加保证金未建模。",
              "connection"));
    if (trial && opts.size() > 1) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(target), 1);
        gtk_button_clicked(GTK_BUTTON(apply));
    }
}
void impact(GtkWidget *page, Doc doc, std::string active, std::function<void(std::string)> remember,
            bool test) {
    Options choices;
    for (auto &s : doc->at("stress").at("scenarios"))
        choices.emplace_back(field(s, "code"), scenario(field(s, "code")));
    auto head = box(true);
    add(page, head);
    auto pick = combo(choices);
    add(head, pick);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(pick), active.c_str());
    auto summary = label("", "section-title");
    add(head, summary, true);
    auto area = box();
    add(page, area);
    auto draw = [doc, pick, summary, area, remember] {
        clear(area);
        remember(chosen(pick));
        auto &s =
            doc->at("stress").at("scenarios").at(gtk_combo_box_get_active(GTK_COMBO_BOX(pick)));
        auto subtitle = "总损益   " + field(s, "pnl") + " USD        净值变化   " +
                        percent(s.at("change")) + "        冲击后   " + field(s, "after") + " USD";
        gtk_label_set_text(GTK_LABEL(summary), subtitle.c_str());
        Rows rows;
        for (auto &v : s.at("rows"))
            rows.push_back({field(v, "symbol"), sector(field(v, "sector")), field(v, "currency"),
                            percent(v.at("weight")), field(v, "value"),
                            percent(v.at("price_shock")), percent(v.at("fx_shock")),
                            field(v, "price"), field(v, "fx"), field(v, "cross"),
                            field(v, "change")});
        grid(area,
             {"标的", "行业", "币种", "权重", "市值", "价格冲击", "汇率冲击", "价格损益",
              "汇率损益", "交叉", "净损益"},
             rows, 328, 3);
        gtk_widget_show_all(area);
    };
    on(pick, "changed", draw);
    draw();
    if (test) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(pick), 0);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(pick), active.c_str());
    }
    add(page, label("全部金额为 USD。美元现金不受汇率冲击，应计项固定 " +
                        field(doc->at("stress"), "accrual") + " USD。交叉项等于市值乘两项冲击。",
                    "muted"));
}
} // namespace
void Terminal::drivers() {
    auto body = box(false, 9);
    add(content, body);
    auto head = box(true);
    add(body, head);
    add(head, label("因子与压力", "page-title"));
    auto subtitle = label(testMode ? "SYNTHETIC    /    USD" : "IBKR FLEX    /    USD", "eyebrow");
    gtk_label_set_line_wrap(GTK_LABEL(subtitle), false);
    add(head, subtitle);
    auto dates = label("", "muted");
    gtk_label_set_xalign(GTK_LABEL(dates), 1);
    add(head, dates, true);
    if (driversDate != value(dateBox)) {
        driversDate = value(dateBox);
        driversPeriod = "ALL";
        scenarioInput = json::object();
        scenarioChoice = "combined";
    }
    auto line = box(true, 8);
    add(body, line);
    auto period = gtk_combo_box_text_new();
    add(line, period);
    auto policy = combo({{"100", "100% 股票"},
                         {"80", "80% 股票"},
                         {"60", "60% 股票"},
                         {"40", "40% 股票"},
                         {"20", "20% 股票"}});
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(policy), std::to_string(policyWeight).c_str());
    add(line, label("Brinson 政策组合", "muted"));
    add(line, policy);
    add(line, label("11 个行业等权  ·  余下资金为美元现金", "muted"), true);
    add(line, button("查看基准与风险", [this] { render(12); }));
    on(policy, "changed", [this, policy] {
        policyWeight = std::stoi(chosen(policy));
        render(14);
    });
    post("/api/flex/drivers",
         {{"as_of", driversDate},
          {"period", driversPeriod},
          {"equity_pct", policyWeight},
          {"scenario", scenarioInput}},
         [this, body, dates, period](const json &out) {
             if (out.empty()) {
                 add(body, label("截至所选日期没有逐日 Flex 结单，请检查日期或在数据中心导入历史。",
                                 "connection"));
                 add(body, button("前往数据中心", [this] { render(5); }));
                 if (testMode)
                     throw std::runtime_error("Missing driver fixture");
                 return;
             }
             auto doc = std::make_shared<const json>(out);
             for (auto &p : out.at("periods")) {
                 auto k = text(p);
                 auto name = k == "ALL"         ? "全部历史"
                             : k.ends_with("Y") ? "近 " + k.substr(0, k.size() - 1) + " 年"
                                                : k + " 年";
                 gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(period), k.c_str(), name.c_str());
             }
             gtk_combo_box_set_active_id(GTK_COMBO_BOX(period), driversPeriod.c_str());
             on(period, "changed", [this, period] {
                 driversPeriod = chosen(period);
                 scenarioInput = json::object();
                 scenarioChoice = "combined";
                 render(14);
             });
             auto span = field(out, "start") + "   →   " + field(out, "end") + "       ·       " +
                         quantityText(out.at("observations")) + " 个结单日";
             gtk_label_set_text(GTK_LABEL(dates), span.c_str());
             auto &linked = out.at("linked");
             stats(body, {{"全期账户 TWR", percent(out.at("twr"))},
                          {"股价贡献 · pp", pp(linked.at("stock_price"))},
                          {"证券与现金汇率贡献 · pp", pp(plotNumber(linked.at("stock_fx")) +
                                                         plotNumber(linked.at("cash_fx")))},
                          {"期末净值 · USD", out.at("stress").at("nav")}});
             auto tabs = gtk_notebook_new();
             gtk_notebook_set_scrollable(GTK_NOTEBOOK(tabs), true);
             add(body, tabs);
             auto page = [tabs](const char *name) {
                 auto p = box(false, 8);
                 gtk_container_set_border_width(GTK_CONTAINER(p), 12);
                 gtk_notebook_append_page(GTK_NOTEBOOK(tabs), p, gtk_label_new(name));
                 return p;
             };
             waterfall(page("市场与汇率"), out);
             brinson(page("Brinson 归因"), out.at("brinson"));
             factors(page("因子暴露"), doc, testMode);
             auto scenarioPage = page("压力测试");
             impact(
                 page("冲击明细"), doc, scenarioChoice, [this](auto s) { scenarioChoice = s; },
                 testMode);
             influence(page("单日影响"), out.at("brinson"));
             bool trial = testMode && scenarioInput.empty();
             scenarioEditor(
                 scenarioPage, doc, scenarioInput,
                 [this](json input) {
                     scenarioInput = std::move(input);
                     scenarioChoice = "custom";
                     driversTab = 3;
                     render(14);
                 },
                 trial);
             if (trial)
                 return;
             if (out.at("unmarked") != 0)
                 add(body, label("部分平仓日缺少收盘价。请刷新本机分类索引。", "connection"));
             add(body, label("顶部为全部结单日，股价贡献按期末汇率折算。相对归因与回归各用共同样本"
                             "，压力测试使用 " +
                                 field(out, "end") + " 的期末仓位。",
                             "muted"));
             add(body, label(testMode ? "模拟数据  /  隔离测试"
                                      : "NASDAQNQGIT  ·  FRED 全球与行业价格指数  ·  Kenneth "
                                        "French 发达市场日因子  ·  当前本机分类",
                             "muted"));
             gtk_widget_show_all(body);
             gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), driversTab);
             g_signal_connect(tabs, "switch-page",
                              G_CALLBACK((+[](GtkNotebook *, GtkWidget *, guint page, gpointer p) {
                                  static_cast<Terminal *>(p)->driversTab = static_cast<int>(page);
                              })),
                              this);
             if (testMode && !scenarioInput.empty()) {
                 testDriverTabs = tabs;
                 auto &sc = out.at("stress").at("scenarios").back();
                 if (out.at("brinson").at("issue") != "" ||
                     out.at("factors").at("account").at("issue") != "" ||
                     sc.at("rows").front().at("price_shock") != -.25)
                     throw std::runtime_error("Synthetic driver scenario did not update");
                 testScenarioRan = true;
             }
         });
}
