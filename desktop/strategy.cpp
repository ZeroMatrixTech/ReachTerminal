#include "window.hpp"
namespace {
using Rows = std::vector<std::vector<std::string>>;
using Doc = std::shared_ptr<const json>;
std::string strategyName(const json &v) {
    return v == "unallocated" ? "未分配" : text(v);
}
std::string pp(const json &v) {
    return v.is_number() ? text(100 * plotNumber(v)) : "—";
}
std::string method(const json &v) {
    if (v == "isin")
        return "ISIN";
    if (v == "adr_cusip")
        return "ADR · CUSIP 交叉匹配";
    if (v == "fund")
        return "ETF · 未穿透";
    return "待确认";
}
void alignNumbers(GtkWidget *tree, int first, int count) {
    for (int i = first; i < count; ++i) {
        auto col = gtk_tree_view_get_column(GTK_TREE_VIEW(tree), i);
        gtk_tree_view_column_set_alignment(col, 1);
        gtk_tree_view_column_set_expand(col, true);
        auto cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(col));
        for (auto c = cells; c; c = c->next)
            g_object_set(c->data, "xalign", 1.f, nullptr);
        g_list_free(cells);
    }
}
void attribution(GtkWidget *page, const json &doc) {
    auto &groups = doc.at("groups");
    Rows rows;
    for (auto &g : groups)
        rows.push_back({field(g, "name"), field(g, "profit"), pp(g.at("linked")), field(g, "fees"),
                        quantityText(g.at("active_days")), percent(g.at("price_return")),
                        percent(g.at("risk_share")), pp(g.at("vol_contribution")),
                        percent(g.at("risk_ex_shock"))});
    rows.push_back({"账户合计", field(doc, "profit"), pp(doc.at("twr")), "—", "—", "—",
                    percent(doc.at("risk_sum")), pp(doc.at("volatility")), "—"});
    auto height = std::clamp(49 + int(rows.size()) * 33, 155, 337);
    auto tree = table(page,
                      {"分组", "净损益 USD", "收益贡献 pp", "股票佣金", "持仓日", "持仓收益率",
                       "风险占比", "波动贡献 pp", "剔除单日后风险占比"},
                      rows, height);
    gtk_tree_view_column_set_expand(gtk_tree_view_get_column(GTK_TREE_VIEW(tree), 0), true);
    alignNumbers(tree, 1, 9);
    auto &peak = doc.at("influential");
    if (!peak.is_null())
        add(page, label(field(peak, "date") + " 的日收益占样本方差的 " +
                            percent(peak.at("variance_share")) +
                            "，为全期最高。末列仅对照剔除这一天后重新计算的风险占比。",
                        "connection"));
    add(page, label("净损益含可归属的现金项目。收益贡献按前一日累计净值链接，pp "
                    "表示百分点。持仓收益率仅复合持仓日的股票价差、汇率与佣金，分母为期初市值加当日"
                    "买入额。",
                    "muted"));
    add(page, label("风险占比以每日分组收益贡献和账户收益的协方差除以账户方差。负值表示样本内抵消了"
                    "部分波动。年化波动贡献可相加。",
                    "muted"));
    if (doc.at("dimension") == "holding")
        add(page, label("按当日批次持有的自然天数划组。跨档后只转入后续损益，卖出时按成交日计龄，关"
                        "联股息按除息日计龄。",
                        "connection"));
    if (doc.at("dimension") == "currency")
        add(page, label("按证券计价币种和现金币种划分，含现金汇兑损益。外汇成交双腿的净差、应计项及"
                        "尾差归入账户项目。",
                        "connection"));
    if (doc.at("dimension") == "strategy" && doc.at("unassigned") != 0)
        add(page,
            label(
                "有 " + quantityText(doc.at("unassigned")) +
                    " 个买入批次未分配。可在「补策略标签」里设置标的默认策略，或单独指定某次买入。",
                "connection"));
}
void heatmap(GtkWidget *page, Doc doc, bool test) {
    auto head = box(true);
    add(page, head);
    auto select = combo({{"matrix", "持仓日收益率"}, {"contribution_matrix", "每日收益贡献"}});
    add(head, select);
    auto note = label("", "muted");
    add(head, note, true);
    if (doc->at("dimension") == "strategy" && doc->at("unassigned") == doc->at("purchases").size())
        add(page, label("目前没有独立的策略标签。可在上方切换至「按行业」或「按标的」查看共同持仓的"
                        "相关性。",
                        "connection"));
    auto frame = box();
    add(page, frame);
    auto draw = [doc, frame, select, note] {
        clear(frame);
        auto key = chosen(select);
        const auto &m = doc->at(key), &rows = doc->at("groups");
        auto caption = key == "matrix" ? "Pearson 相关系数，仅使用两组共同持仓的日期。"
                                       : "按全部结单日计算。无贡献的日期计零，含现金与账户项目。";
        gtk_label_set_text(GTK_LABEL(note), caption);
        auto scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_widget_set_size_request(scroll, -1, std::clamp(80 + int(m.size()) * 50, 160, 368));
        auto grid = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(grid), 4);
        gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
        gtk_container_add(GTK_CONTAINER(scroll), grid);
        add(frame, scroll);
        int n = static_cast<int>(m.size());
        for (int i = 0; i < n; ++i) {
            auto title = std::to_string(i + 1) + "   " + field(rows[i], "name");
            auto row = label(title);
            gtk_label_set_max_width_chars(GTK_LABEL(row), 27);
            gtk_grid_attach(GTK_GRID(grid), row, 0, i + 1, 1, 1);
            auto col = label(std::to_string(i + 1), "muted");
            gtk_label_set_xalign(GTK_LABEL(col), .5f);
            gtk_widget_set_tooltip_text(col, title.c_str());
            gtk_grid_attach(GTK_GRID(grid), col, i + 1, 0, 1, 1);
            for (int j = 0; j < n; ++j) {
                auto &cell = m[i][j];
                auto r = plotNumber(cell.at("r"));
                auto w = gtk_event_box_new();
                gtk_widget_set_size_request(w, 74, 45);
                auto b = box(false, 0);
                auto corr = label(field(cell, "r")),
                     num = label("n " + quantityText(cell.at("n")), "muted");
                for (auto v : {corr, num}) {
                    gtk_label_set_xalign(GTK_LABEL(v), .5f);
                    add(b, v);
                }
                gtk_container_add(GTK_CONTAINER(w), b);
                auto tip = field(rows[i], "name") + " × " + field(rows[j], "name") + "   ·   " +
                           quantityText(cell.at("n")) + " 日";
                gtk_widget_set_tooltip_text(w, tip.c_str());
                auto power = std::isfinite(r) ? std::abs(r) : 0.;
                auto rgba = std::string(r < 0 ? "rgba(199, 77, 97, " : "rgba(18, 164, 146, ") +
                            std::to_string(.06 + power * .48) + ")";
                auto css = gtk_css_provider_new();
                auto style = "* { background-color: " + rgba + "; border-radius: 3px; }";
                gtk_css_provider_load_from_data(css, style.c_str(), -1, nullptr);
                gtk_style_context_add_provider(gtk_widget_get_style_context(w),
                                               GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
                g_object_unref(css);
                gtk_grid_attach(GTK_GRID(grid), w, j + 1, i + 1, 1, 1);
            }
        }
        gtk_widget_show_all(frame);
    };
    on(select, "changed", draw);
    draw();
    if (test) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(select), 1);
        gtk_combo_box_set_active(GTK_COMBO_BOX(select), 0);
    }
    add(page, label("绿色为正，红色为负。n "
                    "为配对样本数。少于两期或任一序列没有波动时留空。样本很短的相关性不稳定。",
                    "muted"));
    if (doc->at("groups").size() > doc->at("matrix").size())
        add(page, label("矩阵展示收益贡献绝对值排序的前 64 组。", "muted"));
}
std::string latest(const json &data, const char *k) {
    for (auto it = data.rbegin(); it != data.rend(); ++it)
        if (it->at(k).is_number())
            return field(*it, k) + "   ·   " + field(*it, "date");
    return "暂无完整窗口";
}
void rollingView(GtkWidget *page, Doc doc, bool test) {
    auto line = box(true);
    add(page, line);
    std::vector<std::pair<std::string, std::string>> names{{"all", "整个账户"}};
    for (auto &g : doc->at("groups"))
        if (g.at("active_days") != 0)
            names.emplace_back(field(g, "key"), field(g, "name"));
    auto choice = combo(names);
    add(line, choice);
    add(line,
        label("Sharpe 按连续结单日超额收益年化。Beta "
              "按连续共同收盘区间计算。分组使用扣佣后的持仓收益率。",
              "muted"),
        true);
    auto area = box(false, 8);
    add(page, area);
    auto paint = [doc, area, choice] {
        clear(area);
        auto key = chosen(choice);
        auto curve = &doc->at("rolling");
        for (auto &g : doc->at("groups"))
            if (g.at("key") == key)
                curve = &g.at("rolling");
        auto charts = box(true, 8);
        gtk_box_set_homogeneous(GTK_BOX(charts), true);
        add(area, charts);
        for (auto k : {"sharpe", "beta"}) {
            auto col = box(false, 6);
            add(charts, col, true);
            auto name = std::string(k) == "sharpe" ? "Sharpe" : "Beta";
            add(col, label(std::string(name) + "     " + latest(*curve, k), "section-title"));
            if (!curve->empty())
                chart(col, *curve, k, name, 1, true);
            else
                add(col, label("所选组的持仓天数不足一个窗口。", "muted"));
        }
        gtk_widget_show_all(area);
    };
    on(choice, "changed", paint);
    paint();
    if (test && names.size() > 1) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(choice), 1);
        gtk_combo_box_set_active(GTK_COMBO_BOX(choice), 0);
    }
    add(page, label("只显示完整窗口的结果，缺少利率、持仓中断、分母为零时留空。基准休市期间合并组合"
                    "收益。图上方列出最后一个有效值及日期。",
                    "muted"));
    if (doc->at("comparison_issue") != "" || doc->at("rate").value("issue", "") != "")
        add(page, label("部分参考序列不可用。可到「基准与风险」更新公开行情，或检查所选日期。",
                        "connection"));
}
void classifications(GtkWidget *page, const json &doc, bool test) {
    Rows rows;
    for (auto &c : doc.at("contracts"))
        rows.push_back({field(c, "symbol"), field(c, "currency"), field(c, "country"),
                        field(c, "sector"), field(c, "industry"), method(c.at("match"))});
    add(page, label("发行国来自 Flex，币种为证券计价币种。行业按本机分类快照回看历史，ETF 不穿透。",
                    "muted"));
    table(page, {"标的", "币种", "发行国", "板块", "行业", "匹配依据"}, rows, 318);
    auto stamp = field(doc, "classification_date");
    if (!test)
        add(page,
            label(stamp.empty() ? "尚未建立本机分类索引。可按桌面说明运行 strategy_metadata.py。"
                                : "FinanceDatabase 市场文件缓存截至 " + stamp +
                                      "。ADR 辅助匹配要求 CUSIP、代码、币种和名称首词一致。",
                  "muted"));
}
void holdingView(GtkWidget *page, const json &doc) {
    Rows rows;
    for (auto &s : doc.at("sales"))
        rows.push_back({field(s, "symbol"), strategyName(s.at("strategy")), field(s, "opened"),
                        field(s, "date"), quantityText(s.at("days")),
                        quantityText(s.at("quantity")),
                        s.at("specific") == true ? "指定批次 · FIFO 估算" : "FIFO"});
    add(page, label("平仓明细按每笔买入拆分。同一笔卖出可能对应多行。持有天数按买卖日期之差计算。",
                    "muted"));
    table(page, {"标的", "策略", "买入", "卖出", "天数", "数量", "匹配"}, rows, 307);
}
} // namespace
void Terminal::strategy() {
    auto root = box(false, 10);
    add(content, root);
    auto head = box(true);
    add(root, head);
    add(head, label("策略绩效", "page-title"));
    auto subtitle = label(testMode ? "SYNTHETIC    /    USD" : "IBKR FLEX    /    USD", "eyebrow");
    gtk_label_set_line_wrap(GTK_LABEL(subtitle), false);
    add(head, subtitle);
    auto dates = label("", "muted");
    gtk_label_set_xalign(GTK_LABEL(dates), 1);
    add(head, dates, true);
    if (strategyDate != value(dateBox)) {
        strategyPeriod = "ALL";
        strategyDate = value(dateBox);
    }
    if (testMode)
        strategyWindow = "20";
    auto controls = box(true, 8);
    add(root, controls);
    auto dim = combo({{"strategy", "按策略"},
                      {"sector", "按板块"},
                      {"industry", "按行业"},
                      {"country", "按发行国"},
                      {"currency", "按币种"},
                      {"holding", "按持仓周期"},
                      {"instrument", "按标的"}});
    auto windowSize =
        combo({{"20", "20 期"}, {"60", "60 期"}, {"120", "120 期"}, {"252", "252 期"}});
    auto market = combo({{"NASDAQNQGIT", "全球全收益"}, {"SP500", "标普 500 价格"}});
    auto rate = combo({{"DGS3MO", "3 个月美国国债"}, {"ZERO", "零利率"}});
    auto period = gtk_combo_box_text_new();
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(dim), strategyDim.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(windowSize), strategyWindow.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(market), riskBenchmark.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(rate), riskRate.c_str());
    for (auto w :
         {dim, period, label("滚动", "muted"), windowSize, label("基准", "muted"), market, rate})
        add(controls, w);
    auto reload = [this, dim, windowSize, market, rate] {
        strategyDim = chosen(dim);
        strategyWindow = chosen(windowSize);
        riskBenchmark = chosen(market);
        riskRate = chosen(rate);
        render(13);
    };
    for (auto w : {dim, windowSize, market, rate})
        on(w, "changed", reload);
    if (!strategyNotice.empty()) {
        add(root, label(strategyNotice, "connection"));
        strategyNotice.clear();
    }
    auto path = "/api/flex/strategy?" + query() + "&dimension=" + strategyDim +
                "&window=" + strategyWindow + "&period=" + strategyPeriod +
                "&benchmark=" + riskBenchmark + "&rate=" + riskRate;
    get(path, [this, root, dates, period](const json &out) {
        if (out.empty()) {
            add(root, label("此日期还没有逐日 Flex 结单。请检查分析日期或导入从首次入金起的历史。",
                            "connection"));
            add(root, button("前往数据中心", [this] { render(5); }));
            if (testMode)
                throw std::runtime_error("Missing synthetic strategy data");
            return;
        }
        auto doc = std::make_shared<const json>(out);
        for (auto &p : doc->at("periods")) {
            auto k = text(p);
            auto name = k == "ALL"         ? "全部历史"
                        : k.ends_with("Y") ? "近 " + k.substr(0, k.size() - 1) + " 年"
                                           : k + " 年";
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(period), k.c_str(), name.c_str());
        }
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(period), strategyPeriod.c_str());
        on(period, "changed", [this, period] {
            strategyPeriod = chosen(period);
            render(13);
        });
        auto span = field(out, "start") + "   →   " + field(out, "end") + "       ·       " +
                    quantityText(out.at("observations")) + " 个结单日";
        gtk_label_set_text(GTK_LABEL(dates), span.c_str());
        stats(root, {{"账户累计 TWR", percent(out.at("twr"))},
                     {"净损益 · USD", out.at("profit")},
                     {"年化波动率", percent(out.at("volatility"))},
                     {"未分配 / 买入批次", quantityText(out.at("unassigned")) + " / " +
                                               std::to_string(out.at("purchases").size())}});
        auto tabs = gtk_notebook_new();
        gtk_notebook_set_scrollable(GTK_NOTEBOOK(tabs), true);
        add(root, tabs);
        auto page = [tabs](const char *name) {
            auto p = box(false, 9);
            gtk_container_set_border_width(GTK_CONTAINER(p), 12);
            gtk_notebook_append_page(GTK_NOTEBOOK(tabs), p, gtk_label_new(name));
            return p;
        };
        attribution(page("收益与风险贡献"), out);
        rollingView(page("滚动指标"), doc, testMode);
        heatmap(page("相关性矩阵"), doc, testMode);
        holdingView(page("持仓周期"), out);
        classifications(page("分类依据"), out, testMode);
        auto edit = page("补策略标签");
        add(edit, label("批次标签优先于标的默认标签，其次沿用导入标签。清除后回到上一级。只修改本机"
                        "分析，历史和以后导入的同一标的均适用。",
                        "muted"));
        auto line = box(true);
        add(edit, line);
        auto target = gtk_combo_box_text_new();
        auto input = entry("");
        gtk_entry_set_placeholder_text(GTK_ENTRY(input), "策略名称");
        gtk_entry_set_max_length(GTK_ENTRY(input), 96);
        add(line, target);
        add(line, input, true);
        Rows rows;
        std::vector<std::string> overrides;
        for (auto &c : out.at("contracts")) {
            auto title = "标的   " + field(c, "symbol") + "   ·   " + field(c, "currency");
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(target), field(c, "key").c_str(),
                                      title.c_str());
            overrides.push_back(field(c, "override"));
            rows.push_back({field(c, "symbol"), "标的默认", "—", "—", "—",
                            overrides.back().empty() ? "沿用导入" : overrides.back()});
        }
        for (auto &t : out.at("purchases")) {
            auto day = field(t, "date") + "   #" + quantityText(t.at("sequence"));
            auto qty = quantityText(t.at("quantity"));
            auto title = field(t, "symbol") + "    " + day + "   × " + qty;
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(target), field(t, "key").c_str(),
                                      title.c_str());
            overrides.push_back(field(t, "override"));
            rows.push_back({field(t, "symbol"), day, qty, quantityText(t.at("remaining")),
                            strategyName(t.at("original")), strategyName(t.at("strategy"))});
        }
        auto fill = [target, input, overrides] {
            int i = gtk_combo_box_get_active(GTK_COMBO_BOX(target));
            if (i >= 0)
                gtk_entry_set_text(GTK_ENTRY(input), overrides.at(i).c_str());
        };
        on(target, "changed", fill);
        if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(target), strategyKey.c_str()))
            gtk_combo_box_set_active(GTK_COMBO_BOX(target), 0);
        auto update = [this, target, input, doc](bool erase) {
            auto key = chosen(target), tag = value(input);
            if (key.empty() || (!erase && tag.empty())) {
                footer("请选择标的或买入批次并填写名称。");
                return;
            }
            json data = {{"as_of", doc->at("end")},
                         {"revision", doc->at("revision")},
                         {"key", key},
                         {"label", erase ? "" : tag}};
            post("/api/flex/strategy/label", data, [this, key, erase](const json &) {
                if (budgetInput.value("dimension", "") == "strategy")
                    budgetInput.erase("targets");
                strategyKey = key;
                strategyNotice =
                    erase ? "已清除本机标签，已重新计算。" : "已保存本机标签，已重新计算。";
                render(13);
            });
        };
        auto save = button("保存标签", [update] { update(false); });
        auto reset = button("清除标签", [update] { update(true); });
        add(line, save);
        add(line, reset);
        for (auto w : {target, input, save, reset})
            gtk_widget_set_sensitive(w, !rows.empty());
        auto tree =
            table(edit, {"标的", "范围 / 日期与序号", "买入量", "剩余量", "导入标签", "当前分配"},
                  rows, 263);
        activateRow(tree, [target](int i) { gtk_combo_box_set_active(GTK_COMBO_BOX(target), i); });
        add(edit, label("双击表格行选择编辑对象。标签和批次明细覆盖截至区间末日的历史，名称最多 96 "
                        "字节，约 32 个汉字。",
                        "muted"));
        if (out.at("specific_sales") != 0)
            add(root, label("截至期末有 " + quantityText(out.at("specific_sales")) +
                                " 笔卖出标记了指定批次，未提供逐笔配对。此处用 FIFO "
                                "估算，可能影响批次策略和持仓周期。",
                            "muted"));
        auto source = testMode ? "模拟参考序列" : riskBenchmark + "   ·   " + riskRate;
        add(root, label(source + "    /    年化 252 期    ·    "
                                 "现金、未能配对的分红、应计项和尾差单列。批次明细从首次入金回放。",
                        "muted"));
        gtk_widget_show_all(root);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), strategyTab);
        g_signal_connect(tabs, "switch-page",
                         G_CALLBACK((+[](GtkNotebook *, GtkWidget *, guint page, gpointer p) {
                             static_cast<Terminal *>(p)->strategyTab = static_cast<int>(page);
                         })),
                         this);
        if (testMode) {
            // The self-test connects only to a test backend with the dedicated fixture.
            testStrategyTabs = tabs;
            if (rows.size() != 3 || !out.at("rolling").back().at("beta").is_number())
                throw std::runtime_error("Invalid synthetic rolling window");
            gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), 5);
            if (strategyKey.empty()) {
                gtk_combo_box_set_active(GTK_COMBO_BOX(target), 1);
                gtk_entry_set_text(GTK_ENTRY(input), "模拟批次");
                gtk_button_clicked(GTK_BUTTON(save));
                return;
            }
            if (!testLabelSaved) {
                if (value(input) != "模拟批次" || out.at("unassigned") != 1 ||
                    out.at("sales").front().at("strategy") != "模拟批次")
                    throw std::runtime_error("Synthetic strategy override did not follow the sale");
                testLabelSaved = true;
                gtk_button_clicked(GTK_BUTTON(reset));
                return;
            }
            if (out.at("unassigned") != 2 || !value(input).empty())
                throw std::runtime_error("Invalid synthetic strategy screen");
            for (int i : {1, 2, 3, 4, 5, 0})
                gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), i);
            gtk_combo_box_set_active(GTK_COMBO_BOX(target), 1);
            gtk_combo_box_set_active(GTK_COMBO_BOX(target), 0);
        }
    });
}
