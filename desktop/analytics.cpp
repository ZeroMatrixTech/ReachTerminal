#include "window.hpp"

namespace {
std::string rangeName(const json &r) {
    auto label = field(r, "label");
    if (label == "ALL")
        return "全部历史";
    if (label == "YTD")
        return "年初至今";
    if (label.ends_with("Y"))
        return "近 " + label.substr(0, label.size() - 1) + " 年";
    return label + (r.value("partial", false) ? " · 部分" : "");
}
std::string quality(const json &r) {
    auto problem = field(r, "issue");
    if (problem == "missing_valuation")
        return "缺少估值 · " + field(r, "break_date");
    if (problem == "nonpositive_base")
        return "净值基数非正 · " + field(r, "break_date");
    if (problem == "invalid_factor")
        return "收益无法链接 · " + field(r, "break_date");
    if (problem == "single_point")
        return "仅一个估值日";
    int stale = r.at("stale_days");
    return stale ? std::to_string(stale) + " 个估值日使用旧报价" : "未发现估值中断";
}
std::string amount(const json &f, const std::string &unit, double divisor) {
    if (f.is_null())
        return "—";
    if (unit.ends_with("/shares") || divisor == 1)
        return quantityText(plotNumber(f.at("value")));
    auto v = plotNumber(f.at("value")) / divisor;
    if (v != 0 && std::abs(v) < .005)
        return v < 0 ? "−<0.005" : "<0.005";
    return text(v);
}
void rangeTable(GtkWidget *parent, const json &ranges) {
    std::vector<std::vector<std::string>> rows;
    for (const auto &r : ranges)
        rows.push_back({rangeName(r), field(r, "start"), field(r, "end"),
                        percent(r.at("cumulative")), percent(r.at("annualized")),
                        percent(r.at("max_drawdown")), field(r, "net_flow"), field(r, "profit"),
                        quality(r)});
    table(parent,
          {"区间", "起始收盘", "截止收盘", "区间收益", "年化", "最大回撤", "净入金 · USD",
           "损益 · USD", "数据提示"},
          rows, std::min(350, 85 + static_cast<int>(rows.size()) * 32));
}
void alignNumbers(GtkWidget *view, int from, int last) {
    for (int i = from; i <= last; ++i) {
        auto col = gtk_tree_view_get_column(GTK_TREE_VIEW(view), i);
        gtk_tree_view_column_set_alignment(col, 1);
        gtk_tree_view_column_set_min_width(col, 127);
        gtk_tree_view_column_set_expand(col, true);
        auto renderers = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(col));
        if (renderers)
            g_object_set(renderers->data, "xalign", 1.0f, "xpad", 10u, nullptr);
        g_list_free(renderers);
    }
}
} // namespace

void Terminal::statements() {
    title("FINANCIAL STATEMENTS  /  AS REPORTED", "三大财报",
          "按披露日期回看历史。双击数值查看原始值、申报编号及来源。");
    if (selected.empty()) {
        add(content, label("在数据中心注册研究标的并导入财报后即可查看。"));
        return;
    }
    get(researchPath(), [this](const json &research) {
        const auto &ins = research.at("instrument_info");
        auto data = std::make_shared<const json>(research.at("statements"));
        auto currency = field(ins, "currency");
        auto controls = box(true);
        add(content, controls);
        auto kind = combo({{"annual", "年度"}, {"quarter", "单季"}, {"instant", "全部时点"}});
        auto scale = combo({{"million", "百万"}, {"thousand", "千"}, {"unit", "原值"}});
        if (data->at("annual").at("periods").empty())
            gtk_combo_box_set_active(GTK_COMBO_BOX(kind),
                                     data->at("quarter").at("periods").empty() ? 2 : 1);
        add(controls,
            label(field(ins, "name") + "   /   " + currency + "   ·   " + field(research, "as_of"),
                  "section-title"),
            true);
        add(controls, label("期间", "muted"));
        add(controls, kind);
        add(controls, label("金额与股数", "muted"));
        add(controls, scale);
        constexpr size_t pageSize = 5;
        auto offset = std::make_shared<size_t>(0);
        auto activeSheet = std::make_shared<int>(0);
        auto pageTitle = label("", "muted");
        auto newer = gtk_button_new_with_label("← 较新");
        auto older = gtk_button_new_with_label("较早 →");
        auto pager = box(true);
        add(pager, pageTitle, true);
        add(pager, newer);
        add(pager, older);
        add(content, pager);
        gtk_widget_set_no_show_all(pager, true);
        auto body = box();
        add(content, body);
        auto redraw = [=] {
            auto mode = chosen(kind), size = chosen(scale);
            if (mode.empty() || size.empty())
                return;
            auto previous = gtk_container_get_children(GTK_CONTAINER(body));
            if (previous && GTK_IS_NOTEBOOK(previous->data)) {
                auto tabs = GTK_NOTEBOOK(previous->data);
                if (gtk_notebook_get_n_pages(tabs) > 1)
                    *activeSheet = gtk_notebook_get_current_page(tabs);
            }
            g_list_free(previous);
            clear(body);
            const auto &group = data->at(mode), &dates = group.at("periods");
            if (dates.size() > pageSize) {
                gtk_widget_show_all(pager);
                gtk_widget_show(pager);
                gtk_widget_show(newer);
                gtk_widget_show(older);
                gtk_widget_show(pageTitle);
            } else
                gtk_widget_hide(pager);
            auto startColumn = *offset, endColumn = std::min(startColumn + pageSize, dates.size());
            gtk_widget_set_sensitive(newer, startColumn > 0);
            gtk_widget_set_sensitive(older, endColumn < dates.size());
            auto caption = dates.empty() ? std::string{}
                                         : "第 " + std::to_string(startColumn + 1) + " – " +
                                               std::to_string(endColumn) + " 期   /   共 " +
                                               std::to_string(dates.size()) + " 期   ·   从新到旧";
            gtk_label_set_text(GTK_LABEL(pageTitle), caption.c_str());
            if (dates.empty()) {
                add(body,
                    label(mode == "quarter" ? "未找到单季披露，累计现金流与全年数据不会拆算为单季。"
                                            : "此期间没有符合币种及披露日条件的报表数据。",
                          "muted"));
                gtk_widget_show_all(body);
                return;
            }
            double divisor = size == "million" ? 1e6 : size == "thousand" ? 1e3 : 1;
            auto tabs = gtk_notebook_new();
            gtk_notebook_set_scrollable(GTK_NOTEBOOK(tabs), true);
            add(body, tabs);
            for (const auto &[sheet, name] : std::vector<std::pair<std::string, std::string>>{
                     {"income", "利润表"}, {"balance", "资产负债表"}, {"cashflow", "现金流量表"}}) {
                if (!group.at("sheets").contains(sheet))
                    continue;
                const auto &lines = group.at("sheets").at(sheet);
                auto page = box();
                gtk_container_set_border_width(GTK_CONTAINER(page), 14);
                gtk_notebook_append_page(GTK_NOTEBOOK(tabs), page, gtk_label_new(name.c_str()));
                std::vector<std::string> headers = {"科目", "单位"};
                for (size_t j = startColumn; j < endColumn; ++j) {
                    const auto &col = dates.at(j);
                    auto start = field(col, "start");
                    headers.push_back((sheet == "balance" ? "" : start + "  →\n") +
                                      field(col, "end"));
                }
                std::vector<std::vector<std::string>> cells;
                size_t disclosed = 0;
                int first = -1;
                for (const auto &row : lines) {
                    auto unit = field(row, "unit");
                    std::vector<std::string> values{field(row, "label"), unit};
                    for (size_t j = startColumn; j < endColumn; ++j) {
                        const auto &f = row.at("cells").at(j);
                        if (!f.is_null()) {
                            ++disclosed;
                            if (first < 0)
                                first = static_cast<int>(cells.size());
                        }
                        values.push_back(amount(f, unit, divisor));
                    }
                    cells.push_back(std::move(values));
                }
                add(page,
                    label("本页已披露 " + std::to_string(disclosed) + " / " +
                              std::to_string(lines.size() * (endColumn - startColumn)) +
                              " 格   ·   横线表示缺失，每股指标保留原值。下方趋势覆盖全部报告期。",
                          "muted"));
                auto view = table(page, headers, cells, sheet == "balance" ? 395 : 315);
                gtk_tree_view_column_set_min_width(gtk_tree_view_get_column(GTK_TREE_VIEW(view), 0),
                                                   190);
                gtk_tree_view_column_set_min_width(gtk_tree_view_get_column(GTK_TREE_VIEW(view), 1),
                                                   105);
                alignNumbers(view, 2, static_cast<int>(headers.size()) - 1);
                auto detail = box();
                add(page, detail);
                auto inspect = [=](int rowIndex, GtkTreeViewColumn *column) {
                    const auto &panel = data->at(mode);
                    const auto &selectedRows = panel.at("sheets").at(sheet);
                    if (rowIndex < 0 || static_cast<size_t>(rowIndex) >= selectedRows.size())
                        return;
                    const auto &row = selectedRows.at(rowIndex), &observations = row.at("cells"),
                               &periods = panel.at("periods");
                    int selectedColumn = -1;
                    for (guint i = 2; i < gtk_tree_view_get_n_columns(GTK_TREE_VIEW(view)); ++i)
                        if (gtk_tree_view_get_column(GTK_TREE_VIEW(view), i) == column)
                            selectedColumn = static_cast<int>(startColumn + i - 2);
                    if (selectedColumn < 0)
                        for (size_t n = startColumn; n < endColumn; ++n)
                            if (!observations[n].is_null()) {
                                selectedColumn = static_cast<int>(n);
                                break;
                            }
                    clear(detail);
                    auto unit = field(row, "unit");
                    if (selectedColumn < 0 || observations.at(selectedColumn).is_null()) {
                        add(detail, label("该科目在所选期间无可用披露。", "muted"));
                    } else {
                        const auto &f = observations.at(selectedColumn);
                        add(detail,
                            label(field(row, "label") + "   " + field(f, "value") + " " + unit +
                                      "    ·    期末 " + field(periods.at(selectedColumn), "end") +
                                      "    ·    披露 " + field(f, "filed"),
                                  "section-title"));
                        auto source =
                            label(field(f, "source") + "   /   " + field(f, "tag") + "   /   " +
                                      field(f, "form") + "   /   " + field(f, "accession") + "\n" +
                                      field(f, "source_url"),
                                  "muted");
                        gtk_label_set_selectable(GTK_LABEL(source), true);
                        add(detail, source);
                    }
                    json points = json::array();
                    for (size_t i = observations.size(); i > 0; --i)
                        points.push_back({{"date", periods.at(i - 1).at("end")},
                                          {"value", observations.at(i - 1).is_null()
                                                        ? json(nullptr)
                                                        : observations.at(i - 1).at("value")}});
                    double factor = unit.ends_with("/shares") ? 1 : divisor;
                    chart(detail, points, "value",
                          field(row, "concept") + "   /   " + unit +
                              (factor == 1e6   ? "  (millions)"
                               : factor == 1e3 ? "  (thousands)"
                                               : ""),
                          factor);
                    gtk_widget_show_all(detail);
                };
                using Inspect = decltype(inspect);
                g_signal_connect_data(
                    view, "row-activated",
                    G_CALLBACK(
                        (+[](GtkTreeView *, GtkTreePath *path, GtkTreeViewColumn *col, gpointer p) {
                            auto row = gtk_tree_path_get_indices(path);
                            if (row)
                                (*static_cast<Inspect *>(p))(row[0], col);
                        })),
                    new Inspect(inspect),
                    +[](gpointer p, GClosure *) { delete static_cast<Inspect *>(p); },
                    G_CONNECT_DEFAULT);
                if (first >= 0)
                    inspect(first, nullptr);
            }
            gtk_widget_show_all(body);
            if (mode != "instant")
                gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), *activeSheet);
        };
        on(kind, "changed", [=] {
            *offset = 0;
            redraw();
        });
        on(older, "clicked", [=] {
            if (*offset + pageSize < data->at(chosen(kind)).at("periods").size()) {
                *offset += pageSize;
                redraw();
            }
        });
        on(newer, "clicked", [=] {
            if (*offset >= pageSize) {
                *offset -= pageSize;
                redraw();
            }
        });
        on(scale, "changed", redraw);
        redraw();
        if (testMode) {
            for (auto id : {"quarter", "instant", "annual"})
                gtk_combo_box_set_active_id(GTK_COMBO_BOX(kind), id);
            for (auto id : {"unit", "million"})
                gtk_combo_box_set_active_id(GTK_COMBO_BOX(scale), id);
            if (data->at("annual").at("periods").size() > pageSize) {
                gtk_button_clicked(GTK_BUTTON(older));
                if (*offset != pageSize)
                    throw std::runtime_error("无法切换财报期间");
                gtk_button_clicked(GTK_BUTTON(newer));
                if (*offset != 0)
                    throw std::runtime_error("无法恢复财报期间");
            }
        }
    });
}

void Terminal::performance() {
    title("PERFORMANCE  /  USD BASE", "长期收益",
          "券商结单与工作区收益分列 · 工作区按日末资金流估算 · 年化采用实际日历天数 / 365");
    historySummary(content, true);
    get("/api/portfolio?" + query(), [this](const json &p) {
        const auto &analysis = p.at("performance"), &years = analysis.at("years");
        auto choices = std::make_shared<json>(analysis.at("ranges"));
        if (choices->empty()) {
            add(content,
                label("尚无可分析的流水。请先导入期初现金、交易及同日价格和汇率。", "muted"));
            return;
        }
        std::vector<std::pair<std::string, std::string>> options;
        for (const auto &r : *choices)
            options.emplace_back(field(r, "label"), rangeName(r));
        for (auto it = years.rbegin(); it != years.rend(); ++it) {
            options.emplace_back(field(*it, "label"), rangeName(*it));
            choices->push_back(*it);
        }
        auto chartData = std::make_shared<const json>(p.at("curve"));
        auto header = box(true);
        add(content, header);
        auto period = combo(options), series = combo({{"return_index", "收益指数"},
                                                      {"drawdown", "回撤 %"},
                                                      {"nav", "净资产 · USD"},
                                                      {"pnl", "累计经济盈亏 · USD"}});
        auto dates = label("", "section-title");
        add(header, dates, true);
        add(header, label("区间", "muted"));
        add(header, period);
        add(header, label("图表", "muted"));
        add(header, series);
        auto body = box();
        add(content, body);
        auto repaint = [=, this] {
            auto n = gtk_combo_box_get_active(GTK_COMBO_BOX(period));
            auto key = chosen(series);
            if (n < 0 || static_cast<size_t>(n) >= choices->size() || key.empty())
                return;
            clear(body);
            const auto &range = choices->at(n);
            auto start = field(range, "start"), end = field(range, "end");
            auto title = start + "    →    " + end + "     ·     " +
                         std::to_string(range.at("observations").get<size_t>()) + " 个估值日";
            gtk_label_set_text(GTK_LABEL(dates), title.c_str());
            stats(body, {{"区间收益", percent(range.at("cumulative"))},
                         {"年化收益", percent(range.at("annualized"))},
                         {"最大回撤", percent(range.at("max_drawdown"))},
                         {"区间损益 · USD", range.at("profit")}});
            auto b = panel(body, quality(range));
            add(b, label("净入金  " + field(range, "net_flow") + " USD     ·     回撤峰值  " +
                             field(range, "peak") + "     ·     谷底  " + field(range, "trough"),
                         "muted"));
            json rows = json::array();
            for (const auto &point : *chartData) {
                if (point.at("date") < start || point.at("date") > end)
                    continue;
                rows.push_back({{"date", point.at("date")}, {"value", point.at(key)}});
            }
            if (key == "return_index" || key == "drawdown") {
                // Range-specific paths are linked by the backend, including post-gap windows.
                double index = 100, peak = 100;
                bool valid = true;
                size_t i = 0;
                for (const auto &v : *chartData) {
                    if (v["date"] < start || v["date"] > end)
                        continue;
                    if (v["nav"].is_null() || v["pnl"].is_null() ||
                        v["date"] == range["break_date"])
                        valid = false;
                    if (valid && v["date"] != start) {
                        if (v.at("factor").is_null())
                            valid = false;
                        else
                            index *= plotNumber(v.at("factor"));
                    }
                    peak = std::max(peak, index);
                    rows.at(i++)["value"] =
                        valid ? json(key == "return_index" ? index : 100 * (index / peak - 1))
                              : json(nullptr);
                }
            }
            chart(b, rows, "value",
                  key == "return_index" ? "LINKED RETURN  /  BASE 100"
                  : key == "drawdown"   ? "DRAWDOWN  /  %"
                  : key == "nav"        ? "NAV  /  USD"
                                        : "ECONOMIC P&L  /  USD",
                  1, true);
            gtk_widget_show_all(body);
        };
        on(period, "changed", repaint);
        on(series, "changed", repaint);
        repaint();
        if (testMode) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(period), static_cast<int>(options.size() - 1));
            for (auto id : {"nav", "pnl", "drawdown", "return_index"})
                gtk_combo_box_set_active_id(GTK_COMBO_BOX(series), id);
            gtk_combo_box_set_active(GTK_COMBO_BOX(period), 0);
        }
        auto b = panel(content, "区间比较");
        rangeTable(b, analysis.at("ranges"));
        add(b,
            label("未满一年不年化。区间起点采用目标日或此前七日内最近收盘，缺少起点时不列该区间。",
                  "muted"));
        b = panel(content, "历年表现");
        rangeTable(b, years);
        add(b, label("年度收益以前一年最后可用收盘为基准。首尾不完整的年度按实际覆盖区间列示。",
                     "muted"));
    });
}

void Terminal::historySummary(GtkWidget *parent, bool full) {
    auto slot = box(false, 8);
    add(parent, slot);
    get("/api/flex/review?" + query(), [this, slot, full](const json &doc) {
        if (doc.empty())
            return;
        const auto &s = doc.at("summary");
        auto b = panel(slot, "IBKR Flex  ·  " + field(s, "from") + "  →  " + field(s, "to") +
                                 "     /     " + quantityText(s.at("days")) + " 个结单日");
        stats(b, {{"券商累计 TWR", percent(s.at("broker_twr"))},
                  {"流水复算 TWR", percent(s.at("computed_twr"))},
                  {"结单净值 · USD", s.at("broker_nav")},
                  {"累计盈亏 · USD", s.at("profit")}});
        add(b, button("查看资金加权收益、损益归因与交易成本", [this] { render(11); }));
        add(b, label("按当日入出金调整期初净值，含应计股息。最低单日收益  " +
                         field(s, "worst_day") + "  " + percent(s.at("worst_return")) +
                         "。大额出金后，较小的收益基数会放大百分比变化。",
                     "muted"));
        if (!full) {
            add(b, button("查看券商曲线与持仓成本对账", [this] { render(10); }));
            return;
        }
        chart(b, doc.at("daily"), "return_index", "IBKR FLEX   /   TWR   ·   BASE 100", 1, true);
        add(b, label("现金核对 " + quantityText(s.at("cash_checks")) + " 项     ·     持仓核对 " +
                         quantityText(s.at("position_checks")) + " 项     ·     最大净值差 " +
                         quantityText(s.at("max_nav_error")) + " USD     ·     最大日收益差 " +
                         quantityText(s.at("max_return_error_bp")) + " 基点",
                     "muted"));
        auto lots = panel(slot, "结单持仓成本  /  本币");
        add(lots, label("成交成本按券商每笔带符号的成本累加。FIFO 差额为先进先出成本减券商成本。" +
                            quantityText(s.at("open_fifo_differences")) + " 项期末差额达到 0.005。",
                        "muted"));
        std::vector<std::vector<std::string>> rows;
        for (const auto &row : doc.at("positions")) {
            auto delta = row.at("fifo_difference").get<double>();
            rows.push_back({field(row, "symbol"), field(row, "currency"),
                            quantityText(row.at("quantity")),
                            quantityText(row.at("broker_average")), field(row, "broker_cost"),
                            field(row, "trade_cost"), field(row, "fifo_cost"),
                            quantityText(row.at("fifo_difference")),
                            std::abs(delta) < .005           ? "一致"
                            : row.at("specific_lot") == true ? "指定批次 SL"
                                                             : "核对批次"});
        }
        table(lots,
              {"标的", "币种", "数量", "券商均价", "券商成本", "成交复算", "FIFO 成本", "FIFO 差额",
               "批次"},
              rows, 220);
        auto flows = panel(slot, "出入金日  /  USD");
        rows.clear();
        double previous = 0;
        for (const auto &r : doc.at("daily")) {
            auto flow = r.at("flow").get<double>();
            if (flow != 0)
                rows.push_back({field(r, "date"), text(previous), text(flow), text(previous + flow),
                                field(r, "reported_nav"), percent(r.at("reported_return")),
                                percent(r.at("computed_return"))});
            previous = r.at("reported_nav").get<double>();
        }
        table(flows,
              {"结单日", "期初净值", "净入金", "收益基数", "期末净值", "券商日收益", "复算日收益"},
              rows, 180);
        add(slot, label("以下为整个工作区的日末资金流估算，使用未逐仓舍入的市值，未计应计股息。",
                        "section-title"));
    });
}

void Terminal::historyImport(GtkWidget *parent) {
    auto b = panel(parent, "IBKR Flex  /  历史流水对账");
    add(b, label("选择从零余额开始的全部逐日 Activity Flex "
                 "XML。可同时选择多份连续报表。核对通过后再确认写入。",
                 "muted"));
    auto pick = button("选择 XML 并预览", [this] {
        auto dialog = gtk_file_chooser_dialog_new(
            "选择逐日 Flex 历史文件", GTK_WINDOW(window), GTK_FILE_CHOOSER_ACTION_OPEN, "取消",
            GTK_RESPONSE_CANCEL, "预览", GTK_RESPONSE_ACCEPT, nullptr);
        auto chooser = GTK_FILE_CHOOSER(dialog);
        gtk_file_chooser_set_select_multiple(chooser, true);
        auto filter = gtk_file_filter_new();
        gtk_file_filter_add_pattern(filter, "*.[xX][mM][lL]");
        gtk_file_chooser_set_filter(chooser, filter);
        if (!testMode) {
            auto path = std::string(g_get_user_data_dir()) + "/ReachTerminal/flex";
            if (g_file_test(path.c_str(), G_FILE_TEST_IS_DIR))
                gtk_file_chooser_set_current_folder(chooser, path.c_str());
        }
        std::vector<std::string> paths;
        int original = revision;
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
            auto names = gtk_file_chooser_get_filenames(chooser);
            for (auto p = names; p; p = p->next)
                paths.emplace_back(static_cast<char *>(p->data));
            g_slist_free_full(names, g_free);
        }
        gtk_widget_destroy(dialog);
        if (paths.empty() || original != revision || stopping)
            return;
        auto body = std::make_shared<json>(json{{"documents", json::array()}});
        request(
            [paths, body](LocalApi &a) {
                a.checkBackend();
                size_t left = 32 * 1024 * 1024;
                for (const auto &path : paths) {
                    std::ifstream f(path, std::ios::binary | std::ios::ate);
                    auto size = f.tellg();
                    if (!f || size <= 0 || static_cast<size_t>(size) > left)
                        throw std::runtime_error("无法读取报表或 XML 合计超过 32 MiB");
                    left -= static_cast<size_t>(size);
                    f.seekg(0);
                    std::string xml(static_cast<size_t>(size), '\0');
                    if (!f.read(xml.data(), size) || f.peek() != std::char_traits<char>::eof())
                        throw std::runtime_error("报表读取失败或文件已变更");
                    body->at("documents").push_back(std::move(xml));
                }
                if (body->dump().size() + 20 > 32 * 1024 * 1024)
                    throw std::runtime_error("编码后的请求超过 32 MiB");
                return a.post("/api/flex/history", *body);
            },
            [this, body](const json &s) {
                auto summary = field(s, "from") + "  →  " + field(s, "to") + "    ·    " +
                               quantityText(s.at("days")) + " 个结单日\n股票成交 " +
                               quantityText(s.at("trades")) + " 笔    换汇 " +
                               quantityText(s.at("conversions")) + " 笔    现金记录 " +
                               quantityText(s.at("cash_transactions")) + " 笔\n券商累计 TWR " +
                               percent(s.at("broker_twr")) + "    复算 " +
                               percent(s.at("computed_twr")) + "\n期末 FIFO 成本差异 " +
                               quantityText(s.at("open_fifo_differences")) +
                               " 项\n确认后将写入本机账本。";
                auto prompt =
                    gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
                                           GTK_BUTTONS_NONE, "%s", "IBKR Flex  ·  核对预览");
                gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(prompt), "%s",
                                                         summary.c_str());
                gtk_dialog_add_buttons(GTK_DIALOG(prompt), "取消", GTK_RESPONSE_CANCEL, "确认导入",
                                       GTK_RESPONSE_ACCEPT, nullptr);
                auto choice = gtk_dialog_run(GTK_DIALOG(prompt));
                gtk_widget_destroy(prompt);
                if (choice != GTK_RESPONSE_ACCEPT || stopping)
                    return;
                (*body)["apply"] = true;
                request([body](LocalApi &a) { return a.post("/api/flex/history", *body); },
                        [this](const json &r) {
                            // A new closing portfolio invalidates previous margin assumptions.
                            budgetDate.clear();
                            budgetInput = json::object();
                            if (pageIndex == 15)
                                render(15);
                            if (pageIndex == 5) {
                                gtk_entry_set_text(GTK_ENTRY(dateBox), field(r, "to").c_str());
                                render(10);
                            }
                            reloadInstruments();
                            footer("历史对账已保存 · 新增 " + quantityText(r.at("inserted")) +
                                   " 条");
                        },
                        {}, true, true);
            });
    });
    gtk_widget_set_sensitive(pick, !testMode);
    add(b, pick);
}

namespace {
using Cells = std::vector<std::vector<std::string>>;
std::string valueText(double n, int digits = 2) {
    std::ostringstream s;
    if (std::abs(n) > 1e8)
        s << std::scientific;
    else
        s << std::fixed;
    s << std::setprecision(digits) << n;
    return s.str();
}
std::string annualText(const json &n) {
    if (!n.is_number())
        return "—";
    return valueText(n.get<double>() * 100) + "%";
}
std::string irrWarning(const json &r) {
    if (r.at("issue").is_null())
        return {};
    auto issue = field(r, "issue");
    if (issue == "multiple_roots")
        return "现金流有多个有效解，无法给出唯一 XIRR。";
    if (issue == "insufficient_dates")
        return "至少需要两个不同日期的非零现金流。";
    if (issue == "one_sign")
        return "缺少方向相反的现金流。";
    if (issue == "no_root")
        return "现金流没有有效的 XIRR。";
    if (issue == "complex_flows")
        return "现金流方向变化过多，未完成唯一性检查。";
    return "收益率超出数值范围或求解不稳定。";
}
const std::map<std::string, std::string> partNames = {{"stock_price", "股票价格变动"},
                                                      {"stock_fx", "持仓汇兑"},
                                                      {"cash_fx", "现金汇兑"},
                                                      {"fx_execution", "换汇成交与日终差额"},
                                                      {"dividend", "现金股息"},
                                                      {"accrual", "应计股息变动"},
                                                      {"interest", "利息"},
                                                      {"tax", "预扣税"},
                                                      {"stock_commission", "股票佣金"},
                                                      {"fx_commission", "换汇佣金"},
                                                      {"other_fee", "其他费用"},
                                                      {"fee_refund", "费用退款"},
                                                      {"rounding", "舍入差额"}};
void impactRows(GtkWidget *parent, const json &r, bool relative) {
    clear(parent);
    auto grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 15);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    auto put = [&](GtkWidget *w, int col, int row) {
        gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
    };
    auto cell = [&](const std::string &s, int col, int row, const char *style = "") {
        auto w = label(s, style);
        if (col > 1)
            gtk_label_set_xalign(GTK_LABEL(w), 1);
        put(w, col, row);
    };
    cell("归因项目", 0, 0, "muted");
    cell(relative ? "累计 TWR 贡献  /  百分点" : "区间损益  /  USD", 1, 0, "muted");
    cell("损益 · USD", 2, 0, "muted");
    cell("贡献 · 百分点", 3, 0, "muted");
    auto rows = r.at("attribution");
    auto key = relative ? "contribution" : "pnl";
    auto size = [&](const json &row) { return std::abs(row.at(key).get<double>()); };
    std::stable_sort(rows.begin(), rows.end(),
                     [&](const json &x, const json &y) { return size(x) > size(y); });
    auto peak = size(rows.at(0));
    int row = 0;
    for (const auto &item : rows) {
        auto id = field(item, "key");
        double usd = plotNumber(item.at("pnl")), pp = plotNumber(item.at("contribution")) * 100;
        if (std::abs(usd) < 1e-10 && std::abs(pp) < 1e-10)
            continue;
        ++row;
        cell(partNames.at(id), 0, row);
        auto bar = gtk_drawing_area_new();
        gtk_widget_set_hexpand(bar, true);
        gtk_widget_set_size_request(bar, 220, 23);
        auto ratio = new double(peak ? plotNumber(item.at(key)) / peak : 0);
        g_signal_connect_data(
            bar, "draw", G_CALLBACK((+[](GtkWidget *w, cairo_t *cr, gpointer p) -> gboolean {
                double v = *static_cast<double *>(p);
                double center = gtk_widget_get_allocated_width(w) / 2.,
                       h = gtk_widget_get_allocated_height(w);
                cairo_set_source_rgb(cr, .11, .18, .23);
                cairo_rectangle(cr, 0, h / 2 - 2, center * 2, 4);
                cairo_fill(cr);
                cairo_set_source_rgb(cr, .32, .43, .50);
                cairo_rectangle(cr, center - 0.5, 0, 1, h);
                cairo_fill(cr);
                if (v < 0)
                    cairo_set_source_rgb(cr, .96, .53, .42);
                else
                    cairo_set_source_rgb(cr, .31, .8, .71);
                cairo_rectangle(cr, center, h / 2 - 5, (center - 2) * v, 10);
                cairo_fill(cr);
                return FALSE;
            })),
            ratio, +[](gpointer p, GClosure *) { delete static_cast<double *>(p); },
            G_CONNECT_DEFAULT);
        put(bar, 1, row);
        auto fmt = [](double n, int places) {
            return std::abs(n) > 0 && std::abs(n) < .5 * std::pow(10., -places)
                       ? std::string("≈ 0")
                       : valueText(n, places);
        };
        cell(fmt(usd, 2), 2, row);
        cell(fmt(pp, 4), 3, row);
    }
    ++row;
    cell("合计", 0, row, "section-title");
    cell(field(r, "profit"), 2, row, "section-title");
    cell(valueText(plotNumber(r.at("twr")) * 100, 4), 3, row, "section-title");
    add(parent, grid);
    gtk_widget_show_all(parent);
}
void showFees(GtkWidget *page, const json &period) {
    const auto &c = period.at("costs");
    Cells lines;
    auto feeRow = [&](const std::string &name, int count, const char *volume, const char *fee,
                      const char *bps) {
        lines.push_back({name, std::to_string(count), field(c, volume), field(c, fee),
                         field(c, bps), count ? text(plotNumber(c.at(fee)) / count) : "—"});
    };
    int buys = c.at("buys"), sells = c.at("sells");
    feeRow("股票买入", buys, "buy_value", "buy_fees", "buy_bps");
    feeRow("股票卖出", sells, "sell_value", "sell_fees", "sell_bps");
    feeRow("股票合计", buys + sells, "stock_value", "stock_fees", "stock_bps");
    feeRow("换汇", c.at("conversions"), "fx_value", "fx_fees", "fx_bps");
    auto view = table(
        page, {"交易类别", "成交笔数", "成交额 · USD", "佣金 · USD", "费率 · bp", "每笔 · USD"},
        lines, 166);
    alignNumbers(view, 1, 5);
    add(page,
        label("按成交额加权。换汇只取货币对第一种货币的成交金额。1 bp 等于 0.01%。", "muted"));
    add(page, label("佣金合计 " + field(c, "commissions") + "    +    其他费用 " +
                        field(c, "other_fees") + "    −    退款 " + field(c, "refunds") +
                        "    =    净费用 " + field(c, "net_fees") + " USD",
                    "section-title"));
    add(page, label("预扣税 " + field(c, "withholding") + " USD，单列核对。加回佣金的区间损益为 " +
                        field(period, "pre_commission_profit") +
                        " USD。缺少成交时买卖报价，无法估算点差或滑点。",
                    "muted"));
    add(page, label("按单笔股票成交额分组  ·  佣金达到成交额 1% 的有 " +
                        quantityText(c.at("at_least_100bps")) + " 笔",
                    "section-title"));
    lines.clear();
    for (const auto &v : c.at("size_bands")) {
        auto limits =
            quantityText(v.at("from")) +
            (v.at("until").is_null() ? " 及以上" : " 至 < " + quantityText(v.at("until")));
        lines.push_back({limits, quantityText(v.at("count")), field(v, "gross"), field(v, "fees"),
                         field(v, "bps"), quantityText(v.at("at_least_100bps"))});
    }
    alignNumbers(
        table(page, {"每笔 · USD", "成交笔数", "成交额", "股票佣金", "费率 · bp", "费率 ≥ 1% 笔数"},
              lines, 166),
        1, 5);
    add(page, label("分月成本与账户损益  /  USD", "section-title"));
    lines.clear();
    for (auto &m : period.at("months"))
        lines.push_back({field(m, "month"), quantityText(m.at("stock_count")), field(m, "gross"),
                         field(m, "stock_fees"), field(m, "stock_bps"),
                         quantityText(m.at("fx_count")), field(m, "fx_fees"), field(m, "pnl")});
    auto monthly = table(page,
                         {"月份", "股票笔数", "股票成交额", "股票佣金", "费率 · bp", "换汇笔数",
                          "换汇佣金", "账户损益"},
                         lines, 220);
    alignNumbers(monthly, 1, 7);
}
} // namespace
void Terminal::investment() {
    title("PERFORMANCE  /  IBKR FLEX", "收益归因",
          "美元本位 · 资金加权收益与时间加权收益 · 已核对的逐日账单");
    get("/api/flex/performance?" + query(), [this](const json &doc) {
        if (doc.empty()) {
            add(content, label("所选日期前没有可用的逐日 Flex "
                               "结单。可调整分析日期，或在数据中心导入完整历史。"));
            add(content, button("前往数据中心", [this] { render(5); }));
            if (testMode)
                throw std::runtime_error("Missing synthetic investment data");
            return;
        }
        auto periods = std::make_shared<const json>(doc.at("periods"));
        auto top = box(true);
        add(content, top);
        auto dates = label("", "section-title");
        add(top, dates, true);
        std::vector<std::pair<std::string, std::string>> options;
        for (auto &r : *periods)
            options.emplace_back(field(r, "label"), rangeName(r));
        auto selector = combo(options);
        add(top, label("结单区间", "muted"));
        add(top, selector);
        auto body = box();
        add(content, body);
        auto currentTab = std::make_shared<int>(0);
        auto paint = [=, this] {
            int n = gtk_combo_box_get_active(GTK_COMBO_BOX(selector));
            if (n < 0 || static_cast<size_t>(n) >= periods->size())
                return;
            clear(body);
            const auto &r = periods->at(n), &irr = r.at("xirr");
            auto title = field(r, "start") + "    →    " + field(r, "end") + "    ·    " +
                         quantityText(r.at("observations")) + " 个结单日";
            gtk_label_set_text(GTK_LABEL(dates), title.c_str());
            stats(body, {{r.at("short_window") == true ? "资金加权 · XIRR 年化外推"
                                                       : "资金加权 · 年化 XIRR",
                          annualText(irr.at("annualized"))},
                         {"时间加权 · 年化 TWR", annualText(r.at("annualized_twr"))},
                         {"累计 TWR", percent(r.at("twr"))},
                         {"净损益 · USD", r.at("profit")}});
            auto message = irrWarning(irr);
            if (r.at("short_window") == true)
                message += " 区间不足 365 天，XIRR 为年化外推，短期数值可能极端。";
            if (!message.empty())
                add(body, label(message, "muted"));
            auto tabs = gtk_notebook_new();
            gtk_notebook_set_scrollable(GTK_NOTEBOOK(tabs), true);
            add(body, tabs);
            auto page = [tabs](const char *name) {
                auto p = box(false, 12);
                gtk_container_set_border_width(GTK_CONTAINER(p), 18);
                gtk_notebook_append_page(GTK_NOTEBOOK(tabs), p, gtk_label_new(name));
                return p;
            };
            auto returns = page("损益来源");
            auto header = box(true);
            add(returns, header);
            add(header,
                label("期初 " + field(r, "opening") + "    +    净入金 " + field(r, "net_flow") +
                          "    +    损益 " + field(r, "profit") + "    =    期末 " +
                          field(r, "closing") + " USD",
                      "section-title"),
                true);
            auto measure = combo({{"usd", "按美元损益"}, {"twr", "按 TWR 贡献"}});
            add(header, measure);
            auto bars = box(false, 4);
            add(returns, bars);
            auto draw = [measure, bars, periods, n] {
                impactRows(bars, periods->at(n), chosen(measure) == "twr");
            };
            on(measure, "changed", draw);
            draw();
            add(returns, label("图中左侧为负，右侧为正。每日贡献按前一日累计收益指数链接。出金后资"
                               "金基数较小时，同等损益影响更大。",
                               "muted"));
            add(returns, label("换汇差额按日终汇率折算两条现金流水。每日最大舍入差 " +
                                   quantityText(r.at("max_residual")) + " USD。",
                               "muted"));
            auto cost = page("交易成本");
            showFees(cost, r);
            auto stocks = page("逐股贡献");
            add(stocks, label("含已清仓标的。净贡献为价格损益与汇兑损益之和扣除股票佣金。股息、预扣"
                              "税和账户费用在损益来源中单列。",
                              "muted"));
            Cells rows;
            for (const auto &item : r.at("assets"))
                rows.push_back({field(item, "symbol"), field(item, "currency"),
                                quantityText(item.at("executions")), field(item, "gross"),
                                field(item, "price"), field(item, "fx"), field(item, "fees"),
                                field(item, "bps"), field(item, "net")});
            auto view = table(stocks,
                              {"标的", "币种", "笔数", "成交额", "价格损益", "持仓汇兑", "佣金",
                               "费率 · bp", "净贡献"},
                              rows, 388);
            alignNumbers(view, 2, 8);
            auto flow = page("XIRR 现金流");
            add(flow, label("采用券商入账日。按投资者视角，入金记负、出金记正。区间起点计入期初净值"
                            "的负值，末日加回"
                            "期末净值。同日金额合并。",
                            "muted"));
            add(flow, label("实际天数 / 365    ·    起点 " + field(r, "anchor") + "    ·    " +
                                quantityText(r.at("elapsed_days")) + " 天    ·    非零现金流日 " +
                                quantityText(irr.at("dates")) + "    ·    净现值残差 " +
                                quantityText(irr.at("residual_usd")) + " USD",
                            "section-title"));
            rows.clear();
            for (auto &f : r.at("payments")) {
                auto day = field(f, "date");
                rows.push_back({day,
                                day == field(r, "end") ? "末日净流量及期末净值"
                                : day == field(r, "anchor") && plotNumber(r.at("opening")) != 0
                                    ? "期初净值"
                                    : "净出入金",
                                quantityText(f.at("amount"))});
            }
            auto flowview = table(flow, {"日期", "计算项目", "投资者现金流 · USD"}, rows, 368);
            alignNumbers(flowview, 2, 2);
            gtk_widget_show_all(body);
            gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), *currentTab);
            g_signal_connect_data(
                tabs, "switch-page",
                G_CALLBACK((+[](GtkNotebook *, GtkWidget *, guint page, gpointer context) {
                    **static_cast<std::shared_ptr<int> *>(context) = static_cast<int>(page);
                })),
                new std::shared_ptr<int>(currentTab),
                +[](gpointer p, GClosure *) { delete static_cast<std::shared_ptr<int> *>(p); },
                G_CONNECT_DEFAULT);
            if (testMode) {
                gtk_combo_box_set_active(GTK_COMBO_BOX(measure), 1);
                gtk_combo_box_set_active(GTK_COMBO_BOX(measure), 0);
                for (int i : {1, 2, 3, 0})
                    gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), i);
            }
        };
        on(selector, "changed", paint);
        paint();
        if (testMode && options.size() > 1) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(selector), 1);
            gtk_combo_box_set_active(GTK_COMBO_BOX(selector), 0);
        }
    });
}
