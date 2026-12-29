#include "window.hpp"
namespace {
using Rows = std::vector<std::vector<std::string>>;
std::string pp(const json &v) {
    return v.is_number() ? text(100 * plotNumber(v)) : "—";
}
std::string nameOf(const std::string &key) {
    if (key == "ALL")
        return "全部历史";
    if (key.ends_with("Y"))
        return "近 " + key.substr(0, key.size() - 1) + " 年";
    return key + " 年";
}
std::string reason(const std::string &why) {
    if (why == "not_cached")
        return "尚未缓存，请更新公开行情";
    if (why == "invalid_cache")
        return "本机数据校验失败，请重新更新";
    if (why == "before_series")
        return "所选日期早于数据覆盖范围";
    if (why == "market_gap")
        return "相邻共同收盘日间隔超过 7 天，已暂停比较";
    if (why == "insufficient_overlap" || why == "no_common_close")
        return "至少需要两个共同收盘日";
    return why;
}
void grid(GtkWidget *parent, const std::vector<std::string> &headings, const Rows &rows, int height,
          int numbers = 1) {
    auto tree = table(parent, headings, rows, height);
    for (int i = numbers; i < static_cast<int>(headings.size()); ++i) {
        auto col = gtk_tree_view_get_column(GTK_TREE_VIEW(tree), i);
        gtk_tree_view_column_set_alignment(col, 1);
        auto cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(col));
        for (auto cell = cells; cell; cell = cell->next)
            g_object_set(cell->data, "xalign", 1.0f, nullptr);
        g_list_free(cells);
    }
}
Rows summaryRow(const std::string &title, const json &v) {
    return {{title, percent(v.at("twr")), percent(v.at("max_drawdown")),
             percent(v.at("volatility")), percent(v.at("downside")), field(v, "sharpe"),
             field(v, "sortino")}};
}
void compareGrid(GtkWidget *parent, const std::string &name1, const json &a,
                 const std::string &name2, const json &b) {
    auto cells = summaryRow(name1, a);
    cells.push_back(summaryRow(name2, b).front());
    grid(parent,
         {"同区间", "累计收益", "最大回撤", "年化波动", "年化下行偏差", "Sharpe", "Sortino"}, cells,
         102);
}
struct Curves {
    Plot dates;
    std::vector<double> other;
    std::vector<bool> flags;
    std::string one, two;
    bool percentScale;
    int hover = -1;
    static constexpr double left = 75, right = 26;
    std::string show(double x) const {
        return text(x) + (percentScale ? "%" : "");
    }
    void paint(GtkWidget *w, cairo_t *cr) const {
        double width = gtk_widget_get_allocated_width(w),
               height = gtk_widget_get_allocated_height(w);
        if (width < left + right + 15 || dates.values.empty())
            return;
        auto at = [&](size_t i) { return left + dates.position(i) * (width - left - right); };
        auto low = percentScale ? 0. : 100., high = low;
        for (auto series : {&dates.values, &other})
            for (auto x : *series) {
                low = std::min(low, x);
                high = std::max(high, x);
            }
        if (high - low < .001) {
            high += .5;
            low -= .5;
        }
        double top = 45, h = height - 79;
        auto y = [&](double v) { return top + (high - v) * h / (high - low); };
        auto color = [&](int i) {
            if (i == 1)
                cairo_set_source_rgb(cr, .31, .85, .77);
            else if (i == 2)
                cairo_set_source_rgb(cr, 1., .73, .34);
            else if (i == 3)
                cairo_set_source_rgb(cr, .94, .46, .54);
            else
                cairo_set_source_rgb(cr, .61, .71, .8);
        };
        auto write = [&](double x, double y, const std::string &s, int k = 0) {
            color(k);
            cairo_move_to(cr, x, y);
            cairo_show_text(cr, s.c_str());
        };
        cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL,
                               CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 12);
        cairo_set_line_width(cr, 1.);
        for (int i = 0; i < 5; ++i) {
            auto v = high - (high - low) * i / 4;
            write(1, y(v) + 4, show(v));
            cairo_set_source_rgb(cr, .16, .23, .29);
            cairo_move_to(cr, left, y(v));
            cairo_line_to(cr, width - right, y(v));
            cairo_stroke(cr);
        }
        write(left, height - 8, dates.dates.front());
        if (dates.dates.size() > 1)
            write(width - right - 78, height - 8, dates.dates.back());
        if (dates.dates.size() > 5 && width > 480) {
            auto m = dates.nearest(.5);
            write(at(m) - 39, height - 8, dates.dates[m]);
        }
        auto line = [&](const std::vector<double> &val, int k) {
            color(k);
            cairo_set_line_width(cr, k == 1 ? 2.1 : 1.75);
            cairo_new_path(cr);
            if (val.empty())
                return;
            cairo_move_to(cr, at(0), y(val.front()));
            for (size_t i = 1; i < val.size(); ++i)
                cairo_line_to(cr, at(i), y(val[i]));
            cairo_stroke(cr);
        };
        line(other, 2);
        line(dates.values, 1);
        for (size_t i = 0; i < flags.size(); ++i)
            if (flags[i]) {
                color(3);
                cairo_arc(cr, at(i), y(dates.values[i]), 3.4, 0, 6.284);
                cairo_fill(cr);
            }
        auto i = hover < 0 ? dates.dates.size() - 1 : static_cast<size_t>(hover);
        if (hover >= 0) {
            cairo_set_source_rgba(cr, .66, .76, .88, .53);
            cairo_set_line_width(cr, 1.);
            cairo_move_to(cr, at(i), top);
            cairo_line_to(cr, at(i), top + h);
            cairo_stroke(cr);
        }
        auto mark = [&](double v, int k) {
            color(k);
            cairo_arc(cr, at(i), y(v), 3.7, 0, 6.284);
            cairo_fill(cr);
        };
        mark(dates.values[i], 1);
        write(left, 19, dates.dates[i]);
        write(left + 112, 19, one + "   " + show(dates.values[i]), 1);
        if (!other.empty()) {
            mark(other[i], 2);
            write(left + 300, 19, two + "   " + show(other[i]), 2);
        }
    }
};
void lines(GtkWidget *page, const json &rows, const char *a, const char *b,
           const std::string &first, const std::string &second, bool pct = false,
           bool flags = false) {
    auto plot = std::make_unique<Curves>();
    plot->one = first;
    plot->two = second;
    plot->percentScale = pct;
    for (const auto &row : rows) {
        plot->dates.dates.push_back(field(row, "date"));
        plot->dates.values.push_back(plotNumber(row.at(a)) * (pct ? 100 : 1));
        if (b)
            plot->other.push_back(plotNumber(row.at(b)) * (pct ? 100 : 1));
        if (flags)
            plot->flags.push_back(row.at("large") == true);
    }
    plot->dates.calendarAxis();
    auto area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 520, 220);
    gtk_widget_add_events(area, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    auto ctx = plot.release();
    g_object_set_data_full(
        G_OBJECT(area), "risk-plot", ctx,
        +[](gpointer data) { delete static_cast<Curves *>(data); });
    g_signal_connect(area, "draw",
                     G_CALLBACK((+[](GtkWidget *w, cairo_t *cr, gpointer p) -> gboolean {
                         static_cast<Curves *>(p)->paint(w, cr);
                         return FALSE;
                     })),
                     ctx);
    g_signal_connect(area, "motion-notify-event",
                     G_CALLBACK((+[](GtkWidget *w, GdkEventMotion *event, gpointer p) -> gboolean {
                         auto &c = *static_cast<Curves *>(p);
                         auto fraction = (event->x - Curves::left) /
                                         std::max(1., gtk_widget_get_allocated_width(w) -
                                                          Curves::left - Curves::right);
                         c.hover = static_cast<int>(c.dates.nearest(fraction));
                         gtk_widget_queue_draw(w);
                         return TRUE;
                     })),
                     ctx);
    g_signal_connect(area, "leave-notify-event",
                     G_CALLBACK((+[](GtkWidget *w, GdkEventCrossing *, gpointer p) -> gboolean {
                         static_cast<Curves *>(p)->hover = -1;
                         gtk_widget_queue_draw(w);
                         return TRUE;
                     })),
                     ctx);
    add(page, area);
}
void marketView(GtkWidget *page, const json &m, bool global, bool test) {
    if (!m.at("issue").get<std::string>().empty()) {
        add(page, label(reason(field(m, "issue")), "section-title"));
        add(page, label("基准缺失时仍可查看结单风险、资金事件与佣金影响。", "muted"));
        return;
    }
    const auto &left = m.at("portfolio"), &right = m.at("market");
    std::string name = global ? "全球全收益" : "标普 500 价格";
    auto header = box(true);
    add(page, header);
    add(header,
        label("同区间组合  " + percent(left.at("twr")) + "     ·     " + name + "  " +
                  percent(right.at("twr")) + "     ·     收益差  " + pp(m.at("difference")) +
                  " 个百分点",
              "section-title"),
        true);
    auto pick = combo({{"growth", "增长指数 · 起点 100"}, {"drawdown", "回撤 · %"}});
    add(header, pick);
    if (m.at("excluded_end") != 0)
        add(page,
            label("行情仅覆盖到 " + field(m, "end") + "，比较双方都已截到这一收盘日。", "muted"));
    auto plot = box();
    add(page, plot);
    auto rows = std::make_shared<const json>(m.at("curve"));
    auto paint = [plot, pick, rows, global] {
        clear(plot);
        bool drawdown = chosen(pick) == "drawdown";
        lines(plot, *rows, drawdown ? "portfolio_dd" : "portfolio",
              drawdown ? "benchmark_dd" : "benchmark", "PORTFOLIO", global ? "NQGIT" : "SP500",
              drawdown);
        gtk_widget_show_all(plot);
    };
    on(pick, "changed", paint);
    paint();
    if (test) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(pick), 1);
        gtk_combo_box_set_active(GTK_COMBO_BOX(pick), 0);
    }
    add(page,
        label(field(m, "start") + " 收盘  →  " + field(m, "end") + " 收盘     ·     " +
                  quantityText(m.at("count")) + " 个共同区间     ·     合并 " +
                  quantityText(m.at("combined_days")) + " 个非共同结单日     ·     前后各排除 " +
                  quantityText(m.at("excluded_start")) + " / " +
                  quantityText(m.at("excluded_end")) + " 日",
              "muted"));
    compareGrid(page, "组合", left, name, right);
    add(page, label("跟踪误差  " + percent(m.at("tracking_error")) + "      信息比率  " +
                        field(m, "information_ratio") + "      Beta  " + field(m, "beta") +
                        "      相关系数  " + field(m, "correlation") + "      相对财富变化  " +
                        percent(m.at("relative")),
                    "section-title"));
    add(page, label("图表从首个共同收盘点开始。鼠标悬停查看历史。表内两条序列按共同收盘区间复算，顶"
                    "部指标覆盖所有结单日。",
                    "muted"));
}
void drawdownView(GtkWidget *page, const json &r) {
    const auto &v = r.at("actual");
    add(page, label("高点  " + field(v, "peak") + "     →     谷底  " + field(v, "trough") +
                        "      ·      " +
                        (v.at("peak").is_null()       ? "未发生回撤"
                         : v.at("recovery").is_null() ? "截至期末仍未收复"
                                                      : "收复  " + field(v, "recovery")),
                    "section-title"));
    lines(page, r.at("curve"), "drawdown", nullptr, "DRAWDOWN", "", true, true);
    add(page,
        label("红点为大额资金事件。回撤以结单 TWR 连乘后的历史高点为基准，区间期初指数为 100。",
              "muted"));
    add(page, label("期末回撤  " + percent(v.at("current_drawdown")) + "       最低日收益  " +
                        percent(v.at("worst_return")) + "  ·  " + field(v, "worst_date") +
                        "       年化下行偏差  " + percent(v.at("downside")),
                    "section-title"));
    if (v.at("worst_variance_share").is_number())
        add(page, label("最低收益日占全期日收益方差的 " + percent(v.at("worst_variance_share")) +
                            "。每一天的占比等于该日收益与全期日均收益之差的平方，除以全部日期的离差"
                            "平方和。",
                        "connection"));
    add(page, label("波动率按日收益样本标准差年化。Sharpe 使用日超额收益的样本标准差。Sortino "
                    "将低于目标的差额平方，对所有结单日取均值后开方。两个比率采用相同的目标利率。",
                    "muted"));
    Rows rows;
    auto &curve = r.at("curve");
    for (auto it = curve.rbegin(); it != curve.rend(); ++it) {
        const auto &d = *it;
        rows.push_back(
            {field(d, "date"), field(d, "index"), percent(d.at("drawdown")),
             percent(d.at("return")), percent(d.at("variance_share")),
             d.at("hurdle").is_null() ? "—" : quantityText(plotNumber(d.at("hurdle")) * 10000),
             pp(d.at("fee_return"))});
    }
    grid(page, {"结单日", "收益指数", "回撤", "日收益", "方差占比", "目标 · bp", "佣金 · 百分点"},
         rows, 220);
}
void eventView(GtkWidget *page, const json &r, bool test) {
    const auto &flow = r.at("flows"), &end = flow.at("end_flow");
    add(page,
        label("大额净入金  " + quantityText(flow.at("large_deposits")) +
                  " 天     ·     大额净出金  " + quantityText(flow.at("large_withdrawals")) +
                  " 天     ·     事件日收益贡献  " + pp(flow.at("large_linked")) + " 个百分点",
              "section-title"));
    add(page, label("大额按净出入金绝对值占前日净值的比例标记。首次入金单列。贡献包含当日市场涨跌与"
                    "费用，外部资金本身不计入损益。",
                    "muted"));
    const json *main = nullptr;
    for (const auto &event : flow.at("events")) {
        if (event.at("large") == true &&
            (!main || std::abs(plotNumber(event.at("base_effect"))) >
                          std::abs(plotNumber(main->at("base_effect")))))
            main = &event;
    }
    if (main)
        add(page, label("基数影响最大    " + field(*main, "date") + "    ·    " +
                            (plotNumber(main->at("flow")) < 0 ? "净出金" : "净入金") + "占期初 " +
                            percent(std::abs(plotNumber(main->at("flow_ratio")))) +
                            "    ·    实际 " + percent(main->at("return")) + "    ·    日末口径 " +
                            percent(main->at("end_flow_return")) + "    ·    佣金 " +
                            pp(main->at("fee_return")) + " 个百分点",
                        "connection"));
    auto top = box(true);
    add(page, top);
    auto options = combo({{"large", "仅大额事件"}, {"all", "全部出入金"}});
    if (flow.at("large_deposits") == 0 && flow.at("large_withdrawals") == 0)
        gtk_combo_box_set_active(GTK_COMBO_BOX(options), 1);
    add(top, options);
    add(top,
        label("美元金额     ·     日末口径用当日损益除以前日净值。基数影响为实际日收益减日末口径。",
              "muted"));
    auto target = box();
    add(page, target);
    auto events = std::make_shared<const json>(flow.at("events"));
    auto update = [events, options, target] {
        clear(target);
        Rows cells;
        for (auto it = events->rbegin(); it != events->rend(); ++it) {
            const auto &e = *it;
            if (chosen(options) == "large" && e.at("large") == false)
                continue;
            cells.push_back(
                {field(e, "date"), field(e, "flow"),
                 e.at("flow_ratio").is_null() ? "初始入金" : percent(e.at("flow_ratio")),
                 field(e, "base"), field(e, "pnl"), percent(e.at("return")),
                 percent(e.at("end_flow_return")), pp(e.at("base_effect")),
                 pp(e.at("fee_return"))});
        }
        grid(target,
             {"结单日", "净入金", "占期初", "收益基数", "净损益", "实际日收益", "日末口径",
              "基数影响 · pp", "佣金 · pp"},
             cells, 246);
        gtk_widget_show_all(target);
    };
    on(options, "changed", update);
    update();
    if (test) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(options), 1);
        gtk_combo_box_set_active(GTK_COMBO_BOX(options), 0);
    }
    add(page, label("敏感性分析  /  仅把大额出入金视作日末发生", "section-title"));
    if (end.is_null())
        add(page, label("日末假设产生低于 −100% 的日收益，未连乘该情景。"));
    else
        compareGrid(page, "实际结单", r.at("actual"), "大额按日末", end);
    add(page, label("假设每日美元损益和次日账本保持原值，仅调整事件日的分母。该情景无法还原真实盘中"
                    "时点。pp 表示百分点。",
                    "muted"));
}
void feesView(GtkWidget *page, const json &r) {
    const auto &c = r.at("costs");
    add(page, label("累计佣金  " + field(c, "paid") + " USD     ·     实际收益贡献  " +
                        pp(c.at("linked")) + " 个百分点     ·     加回后收益变化  " +
                        pp(c.at("sensitivity")) + " 个百分点",
                    "section-title"));
    lines(page, r.at("curve"), "index", "before_fees", "PORTFOLIO", "ADD BACK", false, true);
    compareGrid(page, "实际结单", r.at("actual"), "逐日加回佣金", c.at("before_fees"));
    add(page, label("实际贡献按前一天累计指数加权。加回情景固定每天的真实收益基数，逐日加入股票及换"
                    "汇佣金后再复合。两者受复利影响，不能相加。红点表示大额出入金。",
                    "muted"));
    add(page, label("按对累计收益的影响排序  ·  大额资金事件日的佣金贡献  " +
                        pp(r.at("flows").at("large_fee_linked")) + " 个百分点",
                    "section-title"));
    if (!c.at("events").empty()) {
        const auto &major = c.at("events").at(0);
        add(page, label("佣金拖累最大    " + field(major, "date") + "    ·    当日 " +
                            pp(major.at("fee_return")) + " 个百分点    ·    对区间累计收益贡献 " +
                            pp(major.at("fee_linked")) + " 个百分点",
                        "connection"));
    }
    Rows rows;
    for (const auto &event : c.at("events")) {
        rows.push_back({field(event, "date"), field(event, "base"), field(event, "fees"),
                        percent(event.at("return")), pp(event.at("fee_return")),
                        pp(event.at("fee_linked")), event.at("large") == true ? "是" : "—"});
    }
    grid(page,
         {"结单日", "收益基数 · USD", "佣金 · USD", "日收益", "当日 · pp", "累计贡献 · pp",
          "大额出入金"},
         rows, 223);
    add(page, label("pp "
                    "表示百分点。只加回已入账佣金，保留其他费用、税和退款。无盘中双边报价，未估算点"
                    "差与滑点。",
                    "muted"));
}
} // namespace
void Terminal::benchmarkRisk() {
    auto pageRoot = box(false, 10);
    add(content, pageRoot);
    auto heading = box(true);
    add(pageRoot, heading);
    add(heading, label("基准与风险", "page-title"));
    auto subtitle = label("IBKR FLEX    /    USD", "eyebrow");
    gtk_label_set_line_wrap(GTK_LABEL(subtitle), false);
    add(heading, subtitle);
    auto dates = label("", "muted");
    gtk_label_set_xalign(GTK_LABEL(dates), 1);
    add(heading, dates, true);
    auto controls = box(true, 7);
    add(pageRoot, controls);
    auto index =
        combo({{"NASDAQNQGIT", "纳斯达克全球 · 全收益"}, {"SP500", "标普 500 · 不含股息"}});
    auto rates = combo({{"DGS3MO", "3 个月美国国债"}, {"ZERO", "零利率"}});
    auto threshold =
        combo({{"10", "10%"}, {"20", "20%"}, {"25", "25%"}, {"50", "50%"}, {"100", "100%"}});
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(index), riskBenchmark.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(rates), riskRate.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(threshold), riskThreshold.c_str());
    add(controls, label("基准", "muted"));
    add(controls, index);
    add(controls, label("利率", "muted"));
    add(controls, rates);
    add(controls, label("大额 ≥", "muted"));
    add(controls, threshold);
    auto period = gtk_combo_box_text_new();
    add(controls, period);
    auto update = button("更新公开行情", [this] {
        request([](LocalApi &client) { return client.post("/api/benchmarks/refresh"); },
                [this](const json &out) {
                    riskNotice.clear();
                    for (auto it = out.begin(); it != out.end(); ++it)
                        if (it.value().at("updated") != true) {
                            auto why = field(it.value(), "issue");
                            riskNotice += it.key() +
                                          (why == "download"     ? " 下载失败"
                                           : why == "validation" ? " 校验失败"
                                                                 : " 无法保存") +
                                          "   ";
                        }
                    riskNotice = riskNotice.empty() ? "已更新 FRED 基准与利率"
                                                    : riskNotice + "失败的序列保留原缓存";
                    render(12);
                },
                [this](const std::string &e) {
                    riskNotice = "更新失败 · " + e;
                    render(12);
                },
                false, true);
        footer("正在更新 FRED 基准与利率…");
    });
    gtk_widget_set_tooltip_text(update, "只从 FRED 获取 NQGIT、SP500 与 DGS3MO，不发送账户信息。");
    gtk_widget_set_sensitive(update, !testMode);
    on(update, "clicked", [update] { gtk_widget_set_sensitive(update, false); });
    auto spring = box();
    add(controls, spring, true);
    add(controls, update);
    auto reload = [this, index, rates, threshold] {
        riskBenchmark = chosen(index);
        riskRate = chosen(rates);
        riskThreshold = chosen(threshold);
        riskNotice.clear();
        render(12);
    };
    for (auto w : {index, rates, threshold})
        on(w, "changed", reload);
    if (!riskNotice.empty()) {
        add(pageRoot, label(riskNotice, "connection"));
        riskNotice.clear();
    }
    get("/api/flex/risk?" + query() + "&benchmark=" + riskBenchmark + "&rate=" + riskRate +
            "&flow_pct=" + riskThreshold,
        [this, period, pageRoot, dates](const json &doc) {
            if (doc.empty()) {
                add(pageRoot, label("未找到逐日 Flex 结单，请检查分析日期或导入完整的历史。"));
                add(pageRoot, button("前往数据中心", [this] { render(5); }));
                if (testMode)
                    throw std::runtime_error("No test risk series");
                return;
            }
            auto periods = std::make_shared<const json>(doc.at("periods"));
            for (auto &p : *periods) {
                auto id = field(p, "label");
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(period), id.c_str(),
                                          nameOf(id).c_str());
            }
            if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(period), riskPeriod.c_str()))
                gtk_combo_box_set_active(GTK_COMBO_BOX(period), 0);
            auto &b = doc.at("benchmark"), &rate = doc.at("rate");
            std::string source = testMode ? "模拟序列" : "FRED";
            auto caption = source + "    " + field(b, "id") + " 至 " + field(b, "through") +
                           (riskRate == "ZERO" ? "     ·     目标利率 0%"
                                               : "     ·     DGS3MO 至 " + field(rate, "through")) +
                           "     ·     基准缓存 " + field(b, "fetched");
            if (riskRate != "ZERO")
                caption += "     ·     利率缓存 " + field(rate, "fetched");
            gtk_widget_set_tooltip_text(dates, caption.c_str());
            auto body = box(false, 10);
            add(pageRoot, body);
            auto paint = [this, period, periods, body, dates, caption,
                          issue = field(rate, "issue")] {
                auto idx = gtk_combo_box_get_active(GTK_COMBO_BOX(period));
                if (idx < 0 || static_cast<size_t>(idx) >= periods->size())
                    return;
                clear(body);
                const auto &r = periods->at(idx), &s = r.at("actual");
                riskPeriod = field(r, "label");
                auto span = field(r, "start") + "   →   " + field(r, "end") + "      ·      " +
                            quantityText(s.at("count")) + " 个结单日";
                gtk_label_set_text(GTK_LABEL(dates), span.c_str());
                auto strip = box(true, 8);
                gtk_box_set_homogeneous(GTK_BOX(strip), true);
                add(body, strip);
                auto metric = [strip](const char *title, const std::string &value) {
                    auto f = gtk_frame_new(nullptr);
                    auto b = box(false, 2);
                    gtk_container_set_border_width(GTK_CONTAINER(b), 9);
                    add(b, label(title, "muted"));
                    add(b, label(value, "metric"));
                    gtk_container_add(GTK_CONTAINER(f), b);
                    add(strip, f, true);
                };
                metric("累计 TWR", percent(s.at("twr")));
                metric("最大回撤", percent(s.at("max_drawdown")));
                metric("年化波动率", percent(s.at("volatility")));
                metric("Sharpe · 年化", field(s, "sharpe"));
                metric("Sortino · 年化", field(s, "sortino"));
                if (s.at("rate_count") != s.at("count")) {
                    add(body,
                        label("利率仅覆盖 " + quantityText(s.at("rate_count")) + " 个结单日。" +
                                  (issue.empty() ? "缺少 7 天内可用的前期收益率" : reason(issue)) +
                                  "。可手动切换零利率。",
                              "connection"));
                } else if (s.at("sharpe").is_null() || s.at("sortino").is_null()) {
                    add(body, label("样本不足两期、波动或下行偏差为零时，相应比率留空。", "muted"));
                }
                auto notebook = gtk_notebook_new();
                gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook), true);
                add(body, notebook);
                auto page = [notebook](const char *name) {
                    auto p = box(false, 9);
                    gtk_container_set_border_width(GTK_CONTAINER(p), 12);
                    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), p, gtk_label_new(name));
                    return p;
                };
                marketView(page("基准对比"), r.at("comparison"), riskBenchmark == "NASDAQNQGIT",
                           testMode);
                drawdownView(page("回撤与波动"), r);
                eventView(page("大额出入金"), r, testMode);
                feesView(page("佣金影响"), r);
                add(body, label(caption, "muted"));
                add(body,
                    label("按每年 252 期年化。样本较短或有极端值时，比率可能不稳定。", "muted"));
                add(body, label("国债口径使用上个结单日或之前的最近观测，按实际天数 / 365 "
                                "折算，首日按一天。所有曲线均为历史复算，使用当前缓存版本。",
                                "muted"));
                gtk_widget_show_all(body);
                gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), riskTab);
                g_signal_connect(
                    notebook, "switch-page",
                    G_CALLBACK((+[](GtkNotebook *, GtkWidget *, guint page, gpointer p) {
                        static_cast<Terminal *>(p)->riskTab = static_cast<int>(page);
                    })),
                    this);
                if (testMode) {
                    if (!r.at("comparison").at("issue").get<std::string>().empty() ||
                        !s.at("sortino").is_number() || r.at("flows").at("large_withdrawals") != 1)
                        throw std::runtime_error("Missing synthetic benchmark coverage");
                    for (int i : {1, 2, 3, 0})
                        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), i);
                }
            };
            on(period, "changed", paint);
            paint();
        });
}
