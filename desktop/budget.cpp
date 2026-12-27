#include "window.hpp"

namespace {
using Rows = std::vector<std::vector<std::string>>;
using Options = std::vector<std::pair<std::string, std::string>>;
using Doc = std::shared_ptr<const json>;
using Update = std::function<void(json, int)>;
std::string fmt(double x, int digits = 3) {
    std::ostringstream s;
    s << std::fixed << std::setprecision(digits) << x;
    return s.str();
}
std::string pp(const json &v) {
    return v.is_number() ? fmt(plotNumber(v) * 100) : "—";
}
std::string precise(const json &v) {
    return v.is_number() ? fmt(plotNumber(v), 5) : "—";
}
void grid(GtkWidget *parent, const std::vector<std::string> &columns, const Rows &rows, int height,
          int start = 1) {
    auto tree = table(parent, columns, rows, height);
    for (int i = 0; i < int(columns.size()); ++i) {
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
GtkWidget *small(GtkWidget *p, std::string name, const std::string &v, int width = 8) {
    auto w = entry(v);
    gtk_entry_set_width_chars(GTK_ENTRY(w), width);
    gtk_entry_set_max_width_chars(GTK_ENTRY(w), width + 2);
    add(p, label(name, "muted"));
    add(p, w);
    return w;
}
GtkWidget *line(GtkWidget *page) {
    auto b = box(true, 7);
    add(page, b);
    return b;
}
std::string source(const json &doc) {
    return doc.at("basis") == "history" ? "实际账户" : "期末仓位代理";
}
std::string level(const json &doc) {
    return fmt(plotNumber(doc.at("confidence_bp")) / 100, 1) + "%";
}
void targets(GtkWidget *page, const json &doc, const json &options, Update update) {
    auto key = field(doc, "basis");
    auto &s = doc.at(key);
    if (s.at("issue") != "") {
        add(page, label("本期缺少共同价格、外币汇率或可重放的期末仓位。检查参考数据与分类索引。",
                        "connection"));
        return;
    }
    bool history = key == "history";
    auto &groups = s.at("groups");
    std::map<std::string, std::string> proxy;
    if (!history)
        for (auto &x : s.at("mapping"))
            proxy[field(x, "key")] = field(x, "proxy");
    auto top = line(page);
    add(top, label(s.at("policy") == "equal" ? "等额风险预算" : "自定义风险预算", "section-title"));
    add(top, label("输入预算份数，提交后按总份数折算占比。限额可留空，单位为 %。", "muted"), true);
    auto limits = options.value("limits", json::object());
    auto limit = [&](const char *k, const char *name) {
        return small(top, name,
                     limits.contains(k) ? quantityText(plotNumber(limits.at(k)) * 100) : "", 6);
    };
    auto vol = limit("volatility", "年化波动"), var = limit("var", "VaR"), es = limit("es", "ES");
    auto model = gtk_list_store_new(9, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                    G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                    G_TYPE_STRING);
    auto tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(model));
    g_object_unref(model);
    for (auto &g : groups) {
        auto k = field(g, "key");
        std::vector<std::string> cells = {
            field(g, "name"),
            history ? "结单" : proxy[k],
            s.at("policy") == "equal" ? "1" : fmt(plotNumber(g.at("target")) * 100, 7),
            percent(g.at("target")),
            percent(g.at("vol_share")),
            pp(g.at("vol_gap")),
            pp(g.at("es_contribution")),
            percent(g.at("es_share")),
            pp(g.at("es_gap"))};
        GtkTreeIter it;
        gtk_list_store_append(model, &it);
        for (int i = 0; i < 9; ++i)
            gtk_list_store_set(model, &it, i, cells[i].c_str(), -1);
    }
    int column = 0;
    for (auto title : {"分组", "来源", "预算份数 ✎", "目标", "波动占比", "偏差 pp", "ES 贡献 pp",
                       "ES 占比", "偏差 pp"}) {
        auto cell = gtk_cell_renderer_text_new();
        auto col = gtk_tree_view_column_new_with_attributes(title, cell, "text", column, nullptr);
        gtk_tree_view_column_set_expand(col, true);
        gtk_tree_view_column_set_resizable(col, true);
        if (column >= 2) {
            gtk_tree_view_column_set_alignment(col, 1);
            g_object_set(cell, "xalign", 1.f, nullptr);
        }
        if (column == 2) {
            g_object_set(cell, "editable", TRUE, "foreground", "#5edccd", nullptr);
            g_signal_connect(
                cell, "edited",
                G_CALLBACK((+[](GtkCellRendererText *, gchar *path, gchar *newvalue, gpointer p) {
                    auto data = GTK_LIST_STORE(p);
                    GtkTreeIter it;
                    if (gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(data), &it, path))
                        gtk_list_store_set(data, &it, 2, newvalue, -1);
                })),
                model);
        }
        gtk_tree_view_append_column(GTK_TREE_VIEW(tree), col);
        ++column;
    }
    auto sc = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_widget_set_size_request(sc, -1, 292);
    gtk_container_add(GTK_CONTAINER(sc), tree);
    add(page, sc);
    auto bar = line(page);
    auto note = label("", "connection");
    std::vector<std::string> keys;
    for (auto &g : groups)
        keys.push_back(field(g, "key"));
    auto apply = [=] {
        try {
            json budgets = json::object(), caps = json::object();
            GtkTreeIter it;
            double sum = 0;
            size_t i = 0;
            for (bool ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(model), &it); ok;
                 ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(model), &it)) {
                gchar *raw = nullptr;
                gtk_tree_model_get(GTK_TREE_MODEL(model), &it, 2, &raw, -1);
                std::string v = raw ? raw : "";
                g_free(raw);
                double x = inputNumber(v);
                if (x < 0 || x > 1.e9)
                    throw std::runtime_error("预算份数须为非负数，最多十亿。");
                budgets[keys.at(i++)] = x;
                sum += x;
            }
            if (sum <= 0)
                throw std::runtime_error("预算份数合计须大于零。");
            for (auto &v : budgets)
                v = plotNumber(v) / sum;
            auto addLimit = [&](const char *k, GtkWidget *w) {
                if (value(w).empty())
                    return;
                auto x = inputNumber(value(w));
                if (x <= 0 || x > 10000)
                    throw std::runtime_error("请输入正的百分比限额，或留空。");
                caps[k] = x / 100;
            };
            addLimit("volatility", vol);
            addLimit("var", var);
            addLimit("es", es);
            update({{"targets", budgets}, {"limits", caps}}, 0);
        } catch (const std::exception &e) {
            gtk_label_set_text(GTK_LABEL(note), e.what());
        }
    };
    add(bar, button("应用预算与限额", apply));
    add(bar, button("恢复等额并清空限额", [update] {
            update({{"targets", json::object()}, {"limits", json::object()}}, 0);
        }));
    std::string message;
    for (auto &[key2, v] : s.at("limits").items()) {
        if (!v.at("cap").is_number())
            continue;
        std::string name = key2 == "volatility" ? "波动" : key2 == "var" ? "VaR" : "ES";
        message += name + (v.at("breach").is_null() ? " 数据不足  "
                           : v.at("breach") == true ? " 超限 "
                                                    : " 余量 ");
        if (v.at("remaining").is_number())
            message += fmt(std::abs(plotNumber(v.at("remaining"))) * 100) + " pp   ";
    }
    gtk_label_set_text(GTK_LABEL(note),
                       message.empty() ? "未设置总限额。修改仅在当前窗口生效。" : message.c_str());
    add(bar, note, true);
    add(page, label("偏差为实际风险占比减目标。负贡献可能抵消风险。ES 贡献采用相同尾部日期，ES "
                    "非正时不显示占比。pp 表示百分点。",
                    "muted"));
    if (history)
        add(page,
            label("实际账户使用每日分组损益和结单 TWR，包含费用及现金。没有标签的批次保留未分配。",
                  "muted"));
    else
        add(page, label("期末股票按美元行业价格指数重放，未分类按大盘。外币现金使用结单汇率，美元现"
                        "金和应计项固定。个股特有波动和行业内分散效应未覆盖。",
                        "connection"));
}
void tails(GtkWidget *p, const json &doc) {
    Rows rows;
    for (auto k : {"history", "snapshot"}) {
        auto &m = doc.at(k);
        if (!m.contains("levels"))
            continue;
        bool account = std::string(k) == "history";
        for (auto &v : m.at("levels")) {
            rows.push_back({account ? "实际账户" : "期末仓位代理", quantityText(m.at("count")),
                            level(v), fmt(plotNumber(v.at("effective_days")), 2),
                            percent(v.at("var")), percent(v.at("es")), field(v, "var_usd"),
                            field(v, "es_usd")});
        }
    }
    grid(p,
         {"单日历史模拟", "样本数", "置信度", "尾部天数", "VaR", "ES", "VaR 折算 USD",
          "ES 折算 USD"},
         rows, 207);
    auto &m = doc.at(field(doc, "basis"));
    if (m.at("issue") != "")
        add(p, label("期末代理缺少可用观测。上表仅显示可计算的样本。", "muted"));
    else {
        auto &v = m.at("influence");
        if (v.is_object())
            add(p, label(source(doc) + "    " + level(doc) + "    去掉 " + field(v, "excluded") +
                             " 后    VaR  " + percent(v.at("var")) + "     ES  " +
                             percent(v.at("es")) + "     年化波动  " + percent(v.at("volatility")),
                         "section-title"));
    }
    auto &bt = doc.at("history").at("backtest");
    if (bt.at("observations") == 0)
        add(p, label("实际账户逐日回测需要至少 251 个有效结单日。", "muted"));
    else
        add(p, label("实际账户逐日回测    前 250 日估计 VaR    ·    超越 " +
                         quantityText(bt.at("exceptions")) + " / " +
                         quantityText(bt.at("observations")) + "    ·    超越率 " +
                         percent(bt.at("frequency")),
                     "muted"));
    if (m.at("issue") == "") {
        Rows tail;
        for (auto &x : m.at("tail_days"))
            tail.push_back({field(x, "date"), percent(x.at("loss")), percent(x.at("weight")),
                            pp(x.at("effect"))});
        if (!tail.empty())
            grid(p, {"所选样本尾部日期", "单日损失", "尾部权重", "ES 贡献 pp"}, tail, 157);
    }
    add(p, label("正值表示损失，金额按期末净值折算。尾部不足一天时留空，不足五天时估计对单日尤其敏"
                 "感。剔除单日只用于对照。",
                 "muted"));
}
void factorTrend(GtkWidget *p, Doc doc, bool test) {
    auto &f = doc->at("rolling");
    if (f.at("issue") != "") {
        add(p, label("本机因子未就绪，请先运行 driver_references.py。", "connection"));
        return;
    }
    auto head = line(p);
    auto sample = combo({{"account", "实际账户"}, {"stocks", "期初股票 · 本币价格"}});
    auto pick = combo({{"Mkt-RF", "市场 Beta"},
                       {"SMB", "规模"},
                       {"HML", "价值"},
                       {"RMW", "盈利"},
                       {"CMA", "投资"},
                       {"WML", "动量"},
                       {"intercept", "每日截距"},
                       {"r2", "R²"},
                       {"residual_vol", "残差年化波动"}});
    add(head, sample);
    add(head, pick);
    auto note = label("", "muted");
    add(head, note, true);
    auto area = box(false, 6);
    add(p, area);
    auto paint = [doc, area, pick, sample, note] {
        clear(area);
        auto &m = doc->at("rolling").at(chosen(sample));
        auto key = chosen(pick);
        auto &last = m.at("last");
        auto info = "有效窗口 " + quantityText(m.at("valid")) + "    ·    最长连续样本 " +
                    quantityText(m.at("longest")) + " 天";
        gtk_label_set_text(GTK_LABEL(note), info.c_str());
        if (last.is_null()) {
            add(area, label("没有完整且可估计的窗口。可以缩短窗口或检查数据覆盖。", "connection"));
        } else {
            auto latest = field(last, "from") + "  →  " + field(last, "to");
            auto &curve = m.at("curve");
            for (auto i = curve.rbegin(); i != curve.rend(); ++i)
                if (i->contains(key)) {
                    latest += "      " + key + "  " +
                              fmt(plotNumber(i->at(key)), key == "intercept" ? 6 : 4);
                    if (i->contains(key + "_se"))
                        latest += "      HC1 标准误  " + precise(i->at(key + "_se")) + "      t  " +
                                  field(*i, (key + "_t").c_str());
                    break;
                }
            add(area, label(latest, "section-title"));
            auto first = std::find_if(curve.begin(), curve.end(), [&](const json &row) {
                return row.contains(key) && row.at(key).is_number();
            });
            if (first != curve.end())
                chart(area, json(first, curve.end()), key, key, 1, true);
            Rows r;
            for (auto it = curve.rbegin(); it != curve.rend(); ++it)
                if (it->contains("r2"))
                    r.push_back({field(*it, "date"), precise(it->at("Mkt-RF")),
                                 precise(it->at("SMB")), precise(it->at("HML")),
                                 precise(it->at("RMW")), precise(it->at("CMA")),
                                 precise(it->at("WML")), percent(it->at("r2"))});
            grid(area, {"窗口末日", "市场", "规模", "价值", "盈利", "投资", "动量", "R²"}, r, 142);
        }
        gtk_widget_show_all(area);
    };
    on(sample, "changed", paint);
    on(pick, "changed", paint);
    paint();
    if (test)
        for (int i : {1, 0})
            gtk_combo_box_set_active(GTK_COMBO_BOX(sample), i);
    add(p, label("按连续结单日逐窗回归，缺少因子或持股中断时留空。显示最近有效期，可能早于分析日。",
                 "muted"));
}

void stressInput(GtkWidget *p, Doc doc, Update update, bool trial) {
    auto &j = doc->at("joint");
    auto applied = j.at("inputs");
    auto values = applied.value("shock", json::object());
    auto book = applied.value("options", json::array());
    auto margin = applied.value("margin", json::object());
    auto row = line(p);
    auto input = [&](GtkWidget *target, std::string name, const char *key, double fallback,
                     double mul = 100) {
        return small(target, name, quantityText(values.value(key, fallback) * mul), 6);
    };
    auto spot = input(row, "股票 %", "equity", -.20), fx = input(row, "外汇 %", "fx", -.10),
         vol = input(row, "波动率 pp", "vol_shift", .10),
         rate = input(row, "利率 pp", "rate_shift", 0),
         horizon = input(row, "经过天数", "days", 0, 1),
         mult = input(row, "保证金上调 %", "margin_change", .25);
    auto top = line(p);
    add(top, label("假设欧式期权", "section-title"));
    Options opts;
    std::map<std::string, std::string> symbols;
    std::map<std::string, double> prices;
    for (auto &v : j.at("underlyings")) {
        auto k = field(v, "id");
        symbols[k] = field(v, "symbol");
        prices[k] = plotNumber(v.at("spot"));
        opts.emplace_back(k, symbols[k] + "  " + field(v, "spot"));
    }
    auto name = combo(opts), right = combo({{"put", "看跌"}, {"call", "看涨"}});
    add(top, name);
    add(top, right);
    auto strike = small(top, "行权价", opts.empty() ? "" : quantityText(prices.at(chosen(name))));
    on(name, "changed", [=] {
        if (prices.contains(chosen(name)))
            gtk_entry_set_text(GTK_ENTRY(strike), quantityText(prices.at(chosen(name))).c_str());
    });
    auto contracts = small(top, "张数", "1", 5), multiplier = small(top, "乘数", "100", 5),
         dte = small(top, "到期天数", "90", 5);
    auto line2 = line(p);
    auto iv = small(line2, "隐波 %", "30", 6), interest = small(line2, "利率 %", "3", 6),
         yield = small(line2, "股息率 %", "0", 6);
    auto info = label("修改草稿后请点击联合重估，假设仅在当前会话生效。", "muted");
    auto holdings = std::make_shared<json>(book);
    auto list = box(false, 4);
    add(p, list);
    auto draw = [=] {
        clear(list);
        Rows rows;
        for (auto &v : *holdings) {
            rows.push_back({symbols.at(field(v, "underlying")),
                            v.at("right") == "call" ? "看涨" : "看跌", field(v, "strike"),
                            quantityText(v.at("contracts")), quantityText(v.at("multiplier")),
                            quantityText(v.at("days")), percent(v.at("volatility")),
                            percent(v.at("rate")), percent(v.at("yield"))});
        }
        if (rows.empty())
            add(list,
                label("尚未加入期权。仅支持期末美元股票，以结单收盘价为现价。负张数代表卖出。",
                      "muted"));
        else
            grid(list,
                 {"草稿标的", "方向", "行权价", "张数", "乘数", "到期天数", "隐波", "利率",
                  "股息率"},
                 rows, 104);
        gtk_widget_show_all(list);
    };
    draw();
    auto whole = [](GtkWidget *w, int low, int high) {
        double x = inputNumber(value(w));
        if (x < low || x > high || std::floor(x) != x)
            throw std::runtime_error("请填写有效整数。");
        return static_cast<int>(x);
    };
    auto plus = button("加入期权草稿", [=] {
        try {
            int n = whole(contracts, -100000, 100000);
            if (!n || holdings->size() >= 64)
                throw std::runtime_error("张数须非零，最多 64 条期权。");
            auto x = inputNumber(value(strike)), v = inputNumber(value(iv)) / 100;
            if (x <= 0 || v < .0001 || v > 5)
                throw std::runtime_error("请检查行权价与隐含波动率。");
            holdings->push_back({{"underlying", chosen(name)},
                                 {"right", chosen(right)},
                                 {"strike", x},
                                 {"contracts", n},
                                 {"multiplier", whole(multiplier, 1, 100000)},
                                 {"days", whole(dte, 1, 7300)},
                                 {"volatility", v},
                                 {"rate", inputNumber(value(interest)) / 100},
                                 {"yield", inputNumber(value(yield)) / 100}});
            draw();
            gtk_label_set_text(GTK_LABEL(info), "草稿已变更，请重新估值。");
        } catch (const std::exception &e) {
            gtk_label_set_text(GTK_LABEL(info), e.what());
        }
    });
    gtk_widget_set_sensitive(plus, !opts.empty());
    add(line2, plus);
    add(line2, button("移除末条", [=] {
            if (!holdings->empty())
                holdings->erase(holdings->size() - 1);
            draw();
            gtk_label_set_text(GTK_LABEL(info), "草稿已变更，请重新估值。");
        }));
    auto bar = line(p);
    auto active = gtk_check_button_new_with_label("手动保证金假设 · USD");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(active), !margin.empty() || trial);
    add(bar, active);
    auto amount = [&](GtkWidget *parent, const char *caption, const char *k, const char *example,
                      bool extra = false) {
        return small(parent, caption,
                     margin.contains(k) ? quantityText(margin.at(k))
                     : trial            ? example
                     : extra            ? "0"
                                        : "",
                     9);
    };
    auto elv = amount(bar, "含借贷权益", "equity_loan", "197"),
         initial = amount(bar, "初始要求", "initial", "110"),
         maintenance = amount(bar, "维持要求", "maintenance", "95");
    auto lower = line(p);
    auto add_i = amount(lower, "期权新增初始", "option_initial", "15", true),
         add_m = amount(lower, "新增维持", "option_maintenance", "10", true);
    auto collateral = small(lower, "多头抵押认可 %",
                            quantityText(margin.value("collateral_fraction", 0.) * 100), 6);
    auto enabled = [=] {
        bool state = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(active));
        for (auto w : {elv, initial, maintenance, add_i, add_m, collateral})
            gtk_widget_set_sensitive(w, state);
    };
    on(active, "toggled", enabled);
    enabled();
    auto run = button("联合重估", [=] {
        try {
            auto pc = [](GtkWidget *w) { return inputNumber(value(w)) / 100; };
            json shock = {{"equity", pc(spot)},
                          {"fx", pc(fx)},
                          {"vol_shift", pc(vol)},
                          {"rate_shift", pc(rate)},
                          {"days", whole(horizon, 0, 3650)},
                          {"margin_change", pc(mult)}};
            json joint = {{"shock", shock}, {"options", *holdings}};
            if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(active))) {
                json m = {{"equity_loan", inputNumber(value(elv))},
                          {"initial", inputNumber(value(initial))},
                          {"maintenance", inputNumber(value(maintenance))},
                          {"option_initial", inputNumber(value(add_i))},
                          {"option_maintenance", inputNumber(value(add_m))},
                          {"collateral_fraction", pc(collateral)}};
                joint["margin"] = m;
            }
            update({{"joint", joint}}, 4);
        } catch (const std::exception &e) {
            gtk_label_set_text(GTK_LABEL(info), e.what());
        }
    });
    add(lower, run);
    add(lower, button("清空假设", [update] { update({{"joint", json::object()}}, 3); }));
    add(p, info);
    add(p, label("按所选结单日输入加入期权前的假设权益和要求，另填期权新增要求。隐波和利率变动为百"
                 "分点，保证金调整按比例。重估期限不可超过最早到期日。",
                 "muted"));
    add(p, label("期权和保证金均为假设，未连接委托接口。请勿把其他日期或其他账户的保证金填入此处。"
                 "空头负债全额计入。",
                 "muted"));
    if (trial) {
        if (opts.empty())
            throw std::runtime_error("Missing synthetic USD underlying");
        gtk_entry_set_text(GTK_ENTRY(multiplier), "1");
        gtk_button_clicked(GTK_BUTTON(plus));
        gtk_button_clicked(GTK_BUTTON(run));
    }
}
void greekView(GtkWidget *p, const json &doc) {
    auto &j = doc.at("joint");
    auto &sc = j.at("scenarios");
    auto &z = sc.back();
    auto &m = z.at("margin");
    add(p, label("期末股票与现金  " + field(doc, "end") + "       合计损益  " + field(z, "pnl") +
                     " USD       冲击后净值  " + field(z, "after") + "       净值变化  " +
                     percent(z.at("change")),
                 "section-title"));
    Rows rows;
    std::vector<std::string> captions = {"起始 · 已计权利金", "价格与外汇",
                                         "再计波动率、利率及时间", "再计保证金变动"};
    for (auto &r : sc) {
        auto &a = r.at("margin");
        rows.push_back({captions.at(rows.size()), field(r, "stock_pnl"), field(r, "fx_pnl"),
                        field(r, "option_pnl"), field(r, "after"), field(a, "equity_loan"),
                        field(a, "initial"), field(a, "maintenance"), field(a, "available"),
                        field(a, "excess")});
    }
    grid(p,
         {"情景 · USD", "股价", "汇兑", "期权", "净值", "含借贷权益", "初始", "维持", "可用资金",
          "剩余流动性"},
         rows, 158);
    if (m.is_null())
        add(p, label("没有保证金基线，缓冲和缺口均未知。在「联合情景」填写假设后重估。",
                     "connection"));
    else
        add(p,
            label("手动假设    初始缺口  " + field(m, "initial_shortfall") + "       维持缺口  " +
                      field(m, "shortfall") + "      ·     券商实际要求和强平结果未知。",
                  "connection"));
    if (z.at("legs").empty()) {
        add(p,
            label("没有加入期权。可在「联合情景」选择期末标的、加入假设期权并重新估值。", "muted"));
        return;
    }
    add(p, label("假设期权    净权利金  " + field(z, "premium") + "       股价净 Delta 敞口  " +
                     field(j, "net_delta_usd") + "       Vega / pp  " + field(j, "vega_1pp") +
                     "       Theta / 日  " + field(j, "theta_day") + "       Rho / pp  " +
                     field(j, "rho_1pp"),
                 "section-title"));
    Rows legs;
    size_t i = 0;
    for (auto &leg : z.at("legs")) {
        auto &v = j.at("inputs").at("options").at(i++);
        legs.push_back(
            {field(leg, "symbol") + " " + (v.at("right") == "put" ? "看跌" : "看涨") + " " +
                 quantityText(v.at("strike")) + " / " + quantityText(v.at("days")) + "日",
             quantityText(v.at("contracts")), field(leg, "mark"), field(leg, "shocked_mark"),
             precise(leg.at("delta")), precise(leg.at("gamma")), precise(leg.at("vega_1pp")),
             precise(leg.at("theta_day")), precise(leg.at("rho_1pp")), field(leg, "pnl")});
    }
    grid(p,
         {"标的 · 行权价 / 期限", "张数", "单价", "重估价", "Delta", "Gamma", "Vega", "Theta",
          "Rho", "损益 USD"},
         legs, 125);
    add(p, label("期权损益   全量重估 " + field(z, "option_pnl") + "    ·    希腊值近似 " +
                     field(z, "approximation") + "    ·    差额 " + field(z, "residual") +
                     "    ·    付费后美元现金 " +
                     text(plotNumber(j.at("usd_cash")) - plotNumber(z.at("premium"))),
                 "muted"));
    add(p, label("希腊值已含张数和乘数。以欧式模型全量重估计入净值。假设抵押比例影响含借贷权益，未"
                 "模拟提前行权、流动性、融资和强平。",
                 "muted"));
}
} // namespace

void Terminal::budget() {
    auto root = box(false, 9);
    add(content, root);
    auto top = line(root);
    add(top, label("风险预算", "page-title"));
    auto subtitle = label(testMode ? "SYNTHETIC    /    USD" : "IBKR FLEX    /    USD", "eyebrow");
    gtk_label_set_line_wrap(GTK_LABEL(subtitle), false);
    add(top, subtitle);
    auto dates = label("", "muted");
    gtk_label_set_xalign(GTK_LABEL(dates), 1);
    add(top, dates, true);
    if (budgetDate != value(dateBox)) {
        budgetDate = value(dateBox);
        budgetInput = {{"as_of", budgetDate}, {"window", testMode ? 30 : 60}};
        budgetTab = 0;
    }
    auto params = budgetInput;
    auto reset = button("重置假设", [this] {
        budgetDate.clear();
        render(15);
    });
    add(top, reset);
    auto body = box(false, 9);
    add(root, body);
    request([params](LocalApi &a) { return a.post("/api/flex/budget", params); },
            [this, body, dates](const json &out) { showBudget(body, dates, out); });
}

void Terminal::showBudget(GtkWidget *root, GtkWidget *dates, const json &out) {
    auto params = budgetInput;
    if (out.empty()) {
        add(root, label("截至所选日期没有可用的逐日 Flex 结单。", "connection"));
        if (testMode)
            throw std::runtime_error("Missing synthetic budget");
        return;
    }
    auto doc = std::make_shared<const json>(out);
    auto &m = out.at(field(out, "basis"));
    std::string span = field(out, "start") + " → " + field(out, "end") + "    ·    " + source(out);
    if (m.contains("count"))
        span += "    " + quantityText(m.at("count")) + " 个观测";
    gtk_label_set_text(GTK_LABEL(dates), span.c_str());
    auto bar = line(root);
    auto select = [&](const Options &choices, std::string k, bool integer = false) {
        auto w = combo(choices);
        auto current = integer ? quantityText(out.at(k)) : text(out.at(k));
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(w), current.c_str());
        add(bar, w);
        on(w, "changed", [this, w, k, integer] {
            auto v = chosen(w);
            if (v.empty())
                return;
            budgetInput[k] = integer ? json(std::stoi(v)) : json(v);
            if (k == "period" || k == "basis" || k == "dimension")
                budgetInput.erase("targets");
            if (k == "period")
                budgetInput.erase("joint");
            render(15);
        });
        return w;
    };
    Options periods;
    for (auto &x : out.at("periods"))
        periods.emplace_back(text(x), x == "ALL" ? "全部历史" : text(x));
    select(periods, "period");
    select({{"history", "实际账户"}, {"snapshot", "期末仓位代理"}}, "basis");
    auto dim = select({{"sector", "板块"},
                       {"industry", "行业"},
                       {"strategy", "策略"},
                       {"instrument", "标的"},
                       {"country", "国家"},
                       {"currency", "币种"},
                       {"holding", "持仓周期"}},
                      "dimension");
    gtk_widget_set_sensitive(dim, out.at("basis") == "history");
    add(bar, label("置信度", "muted"));
    select({{"9500", "95%"}, {"9750", "97.5%"}, {"9900", "99%"}}, "confidence_bp", true);
    add(bar, label("回归窗口", "muted"));
    select({{"30", "30 日"}, {"60", "60 日"}, {"120", "120 日"}, {"252", "252 日"}}, "window",
           true);
    auto t = m.value("selected", json::object());
    stats(root, {{"年化波动率", percent(m.value("volatility", json(nullptr)))},
                 {"单日 VaR · " + level(out), percent(t.value("var", json(nullptr)))},
                 {"单日 ES · " + level(out), percent(t.value("es", json(nullptr)))},
                 {"期末净值 · USD", out.at("nav")}});
    auto tabs = gtk_notebook_new();
    add(root, tabs);
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(tabs), true);
    auto page = [tabs](const char *name) {
        auto b = box(false, 8);
        gtk_container_set_border_width(GTK_CONTAINER(b), 12);
        gtk_notebook_append_page(GTK_NOTEBOOK(tabs), b, gtk_label_new(name));
        return b;
    };
    Update apply = [this, params, root, dates](json update, int tab) {
        if (budgetDate != value(dateBox)) {
            footer("分析日期已修改，请先刷新再编辑假设。");
            return;
        }
        auto next = params;
        next.update(update);
        // Keep the draft and last valid view intact on input errors.
        request([next](LocalApi &a) { return a.post("/api/flex/budget", next); },
                [this, next, tab, root, dates](const json &result) {
                    if (budgetDate != value(dateBox)) {
                        render(15);
                        return;
                    }
                    // Invalidate queued replies before destroying the previous widgets.
                    ++revision;
                    clear(root);
                    budgetInput = next;
                    budgetTab = tab;
                    showBudget(root, dates, result);
                });
    };
    targets(page("风险分配"), out, params, apply);
    tails(page("VaR 与 ES"), out);
    factorTrend(page("滚动因子"), doc, testMode);
    auto edit = page("联合情景");
    greekView(page("Greeks 与保证金"), out);
    bool trial = testMode && !params.contains("joint");
    stressInput(edit, doc, apply, trial);
    if (trial)
        return;
    if (out.at("basis") == "snapshot" && m.at("issue") == "")
        add(root, label("有效区间  " + field(m, "from") + " → " + field(m, "to") +
                            "    ·    数据不齐排除 " + quantityText(m.at("omitted")) +
                            " 个区间。价格已含指数内部汇率影响。",
                        "muted"));
    else
        add(root, label("历史分配反映实际持仓和资金变化。滚动因子始终使用账户或期初股票，联"
                        "合情景固定期末仓位。",
                        "muted"));
    gtk_widget_show_all(root);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), budgetTab);
    g_signal_connect(tabs, "switch-page",
                     G_CALLBACK((+[](GtkNotebook *, GtkWidget *, guint page, gpointer p) {
                         static_cast<Terminal *>(p)->budgetTab = static_cast<int>(page);
                     })),
                     this);
    if (testMode) {
        auto &sc = out.at("joint").at("scenarios").back();
        if (sc.at("legs").size() != 1 || !sc.at("margin").is_object() ||
            out.at("rolling").at("account").at("valid") == 0 || m.at("selected").at("es").is_null())
            throw std::runtime_error("Synthetic budget scenario not applied");
        testBudgetTabs = tabs;
    }
}
