#pragma once
#include "api.hpp"
#include "widgets.hpp"
#include <cerrno>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <unistd.h>
class Terminal {
    struct Job {
        int revision;
        bool global;
        bool durable;
        std::function<json(LocalApi &)> work;
        std::function<void(const json &)> done;
        std::function<void(const std::string &)> failed;
    };
    struct Completion {
        Terminal *owner;
        std::shared_ptr<std::atomic<bool>> life;
        Job job;
        json data;
        std::string error;
    };
    std::atomic<bool> stopping{false};
    std::shared_ptr<std::atomic<bool>> life = std::make_shared<std::atomic<bool>>(true);
    LocalApi api, brokerApi;
    std::mutex mutex;
    std::condition_variable cv;
    std::queue<Job> queue, brokerQueue;
    std::thread worker, brokerWorker;
    std::atomic<int> revision{0}, pending{0};
    GtkWidget *window, *content, *status, *instrumentBox, *dateBox, *scroll;
    GtkWidget *registrationCIK = nullptr;
    unsigned long brokerQuery = 0, loginCheck = 0;
    int writes = 0;
    std::vector<GtkWidget *> navButtons;
    json instruments = json::array();
    std::string selected, contract;
    int pageIndex = 0;
    std::string riskBenchmark = "NASDAQNQGIT", riskRate = "DGS3MO", riskThreshold = "20",
                riskPeriod = "ALL", riskNotice;
    int riskTab = 0, strategyTab = 0, driversTab = 0, policyWeight = 100;
    std::string driversDate, driversPeriod = "ALL", scenarioChoice = "combined";
    json scenarioInput = json::object();
    GtkWidget *testDriverTabs = nullptr;
    bool testScenarioRan = false;
    std::string strategyDim = "strategy", strategyPeriod = "ALL", strategyWindow = "60",
                strategyDate, strategyNotice, strategyKey;
    guint monitor = 0;
    int64_t deadline = 0;
    bool brokerBusy = false, testMode = false, connected = false;
    std::string budgetDate;
    json budgetInput = json::object();
    int budgetTab = 0;
    GtkWidget *testBudgetTabs = nullptr;
    int testPage = -1;
    GtkWidget *testStrategyTabs = nullptr;
    bool testLabelSaved = false;
    std::string snapshot;
    bool testFailed = false, testCompleted = false;
    bool staleMarginDropped = false, marginVerified = false;
    json lastHedge;
    GtkListStore *hedgeStore = nullptr;
    static std::string today() {
        std::time_t now = std::time(nullptr);
        std::tm t{};
        gmtime_r(&now, &t);
        char b[32];
        std::strftime(b, sizeof b, "%Y-%m-%d", &t);
        return b;
    }
    std::string query() const {
        return "as_of=" + LocalApi::encode(value(dateBox));
    }
    std::string researchPath() const {
        return "/api/research?instrument=" + LocalApi::encode(selected) + "&" + query();
    }
    void footer(const std::string &s) {
        gtk_label_set_text(GTK_LABEL(status), s.c_str());
    }
    void request(std::function<json(LocalApi &)> work, std::function<void(const json &)> done,
                 std::function<void(const std::string &)> failed = {}, bool global = false,
                 bool durable = false, bool broker = false) {
        footer("正在连接本地 C++ 服务…");
        pending++;
        if (durable)
            ++writes;
        {
            std::lock_guard lock(mutex);
            (broker ? brokerQueue : queue)
                .push({revision.load(), global, durable, std::move(work), std::move(done),
                       std::move(failed)});
        }
        cv.notify_all();
    }
    void get(const std::string &path, std::function<void(const json &)> done) {
        request([path](LocalApi &a) { return a.get(path); }, std::move(done), {}, false, false,
                path.starts_with("/api/ibkr/"));
    }
    void post(const std::string &path, const json &body, std::function<void(const json &)> done) {
        bool durable = path == "/api/import" || path == "/api/notes" || path == "/api/valuations" ||
                       path == "/api/hedge/models" || path == "/api/sec/fetch" ||
                       path == "/api/sec/reindex" || path == "/api/market/daily" ||
                       path == "/api/news/fetch" || path == "/api/macro/fetch" ||
                       path == "/api/ibkr/settings" || path == "/api/ibkr/prepare" ||
                       path == "/api/flex/strategy/label";
        request([path, body](LocalApi &a) { return a.post(path, body); }, std::move(done), {},
                false, durable, path.starts_with("/api/ibkr/"));
    }
    void show() {
        gtk_widget_show_all(content);
    }
    void title(const std::string &eyebrow, const std::string &name, const std::string &sub) {
        add(content, label(eyebrow, "eyebrow"));
        add(content, label(name, "page-title"));
        add(content, label(sub, "muted"));
    }
    void stopMonitor() {
        ++loginCheck;
        brokerBusy = false;
        if (monitor) {
            g_source_remove(monitor);
            monitor = 0;
        }
        deadline = 0;
    }
    std::string chooseFile(bool save, const std::string &title) {
        auto dialog = gtk_file_chooser_dialog_new(
            title.c_str(), GTK_WINDOW(window),
            save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN, "取消",
            GTK_RESPONSE_CANCEL, save ? "保存" : "打开", GTK_RESPONSE_ACCEPT, nullptr);
        if (save)
            gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), true);
        std::string path;
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
            auto p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
            if (p) {
                path = p;
                g_free(p);
            }
        }
        gtk_widget_destroy(dialog);
        return path;
    }
    void uri(const std::string &u) {
        if (!(u.starts_with("https://") || u.starts_with("http://")))
            throw std::runtime_error("仅允许 HTTP/HTTPS 来源链接");
        GError *error = nullptr;
        if (!gtk_show_uri_on_window(GTK_WINDOW(window), u.c_str(), GDK_CURRENT_TIME, &error)) {
            std::string m = error ? error->message : "无法打开授权页面";
            g_clear_error(&error);
            throw std::runtime_error(m);
        }
    }
    void stats(GtkWidget *parent, const std::vector<std::pair<std::string, json>> &items) {
        auto grid = gtk_grid_new();
        gtk_grid_set_column_homogeneous(GTK_GRID(grid), true);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
        int n = 0;
        for (auto &[name, v] : items) {
            auto frame = gtk_frame_new(nullptr);
            auto b = box();
            gtk_container_set_border_width(GTK_CONTAINER(b), 18);
            add(b, label(name, "muted"));
            add(b, label(text(v), "metric"));
            gtk_container_add(GTK_CONTAINER(frame), b);
            int index = n++;
            gtk_grid_attach(GTK_GRID(grid), frame, index % 4, index / 4, 1, 1);
        }
        add(parent, grid);
    }
    void syncRegistration() {
        if (!registrationCIK)
            return;
        std::string cik;
        for (const auto &i : instruments)
            if (i.at("id") == selected)
                cik = i.value("sec_cik", std::string());
        gtk_entry_set_text(GTK_ENTRY(registrationCIK), cik.c_str());
    }
    void reloadInstruments(std::string prefer = {}) {
        request([](LocalApi &a) { return a.get("/api/instruments"); },
                [this, prefer](const json &rows) {
                    auto keep = prefer.empty() ? selected : prefer;
                    connected = false;
                    instruments = rows;
                    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(instrumentBox));
                    for (auto &i : rows)
                        gtk_combo_box_text_append(
                            GTK_COMBO_BOX_TEXT(instrumentBox), i["id"].get<std::string>().c_str(),
                            (field(i, "symbol") + " · " + field(i, "name")).c_str());
                    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(instrumentBox), keep.c_str()) &&
                        !rows.empty())
                        gtk_combo_box_set_active(GTK_COMBO_BOX(instrumentBox), 0);
                    connected = true;
                    syncRegistration();
                    if (pageIndex == 1 || pageIndex == 2 || pageIndex == 4 || pageIndex == 9)
                        render(pageIndex);
                    footer("研究标的列表已更新");
                },
                {}, true);
    }
    void overview();
    void research();
    void valuation();
    void risk();
    void news();
    void data();
    void hedge();
    void margin();
    void macro();
    void statements();
    void performance();
    void investment();
    void benchmarkRisk();
    void strategy();
    void drivers();
    void budget();
    void showBudget(GtkWidget *root, GtkWidget *dates, const json &out);
    void historySummary(GtkWidget *parent, bool full);
    void historyImport(GtkWidget *parent);
    void gatewayCheck(GtkWidget *line, GtkWidget *prepare, GtkWidget *results);
    json hedgeInputs(GtkWidget *ccy, GtkWidget *spotShock, GtkWidget *volShock, GtkWidget *days);
    void hedgeResult(GtkWidget *result, const json &r);
    void preview();
    void render(int page) {
        stopMonitor();
        registrationCIK = nullptr;
        ++brokerQuery;
        revision++;
        brokerBusy = false;
        contract.clear();
        pageIndex = page;
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)),
                                 0);
        clear(content);
        for (size_t i = 0; i < navButtons.size(); ++i) {
            auto ctx = gtk_widget_get_style_context(navButtons[i]);
            if (static_cast<int>(i) == page)
                gtk_style_context_add_class(ctx, "selected");
            else
                gtk_style_context_remove_class(ctx, "selected");
        }
        switch (page) {
        case 0:
            overview();
            break;
        case 1:
            research();
            break;
        case 2:
            valuation();
            break;
        case 3:
            risk();
            break;
        case 4:
            news();
            break;
        case 5:
            data();
            break;
        case 6:
            hedge();
            break;
        case 7:
            margin();
            break;
        case 8:
            macro();
            break;
        case 9:
            statements();
            break;
        case 10:
            performance();
            break;
        case 11:
            investment();
            break;
        case 12:
            benchmarkRisk();
            break;
        case 13:
            strategy();
            break;
        case 14:
            drivers();
            break;
        case 15:
            budget();
            break;
        }
        show();
    }

  public:
    Terminal(int port, bool selftest, const std::string &image)
        : api(port, selftest ? "test" : "user", stopping),
          brokerApi(port, selftest ? "test" : "user", stopping), testMode(selftest),
          snapshot(image) {
        window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window), "ReachTerminal · 原生桌面终端");
        gtk_window_set_default_size(GTK_WINDOW(window), 1440, 940);
        gtk_widget_set_size_request(window, 1050, 650);
        auto shell = box(true, 0);
        gtk_container_add(GTK_CONTAINER(window), shell);
        auto rail = box(false, 6);
        gtk_widget_set_size_request(rail, 210, -1);
        gtk_style_context_add_class(gtk_widget_get_style_context(rail), "rail");
        gtk_container_set_border_width(GTK_CONTAINER(rail), 18);
        auto railScroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(railScroll), GTK_POLICY_NEVER,
                                       GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(railScroll), rail);
        add(shell, railScroll);
        add(rail, label("R ↗  REACH", "brand"));
        add(rail, label("TERMINAL / NATIVE C++", "eyebrow"));
        add(rail, label("投资研究工作区", "muted"));
        const std::vector<std::string> names = {
            "◫  组合总览",   "⌕  公司研究", "ƒ  估值工作台", "◇  风险与策略",
            "≋  新闻与研究", "▤  数据中心", "Δ  衍生品对冲", "◴  保证金监控",
            "◎  宏观数据",   "▥  三大财报", "↗  长期收益",   "±  收益归因",
            "≋  基准与风险", "◩  策略绩效", "◈  因子与压力", "▨  风险预算"};
        navButtons.resize(names.size());
        for (size_t i : {0, 10, 11, 12, 13, 14, 15, 1, 9, 2, 3, 4, 6, 7, 8, 5}) {
            auto b = button(names[i], [this, i] {
                if (connected)
                    render(static_cast<int>(i));
            });
            navButtons[i] = b;
            add(rail, b);
        }
        auto space = box();
        add(rail, space, true);
        add(rail, label("LOCAL · DEVICE ISOLATED", "eyebrow"));
        add(rail, label("C++ / GTK / PostgreSQL\nv0.1.0 · 只读券商接入", "muted"));
        auto main = box(false, 0);
        add(shell, main, true);
        auto top = box(true);
        gtk_container_set_border_width(GTK_CONTAINER(top), 16);
        add(main, top);
        add(top, label(selftest ? "TEST / SYNTHETIC" : "LOCAL / PRIVATE", "eyebrow"));
        instrumentBox = gtk_combo_box_text_new();
        gtk_widget_set_hexpand(instrumentBox, true);
        add(top, instrumentBox, true);
        dateBox = entry(selftest ? "2026-10-09" : today());
        gtk_widget_set_size_request(dateBox, 135, -1);
        add(top, label("分析日期"));
        add(top, dateBox);
        add(top, button("刷新", [this] {
                if (connected)
                    render(pageIndex);
            }));
        scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC,
                                       GTK_POLICY_AUTOMATIC);
        content = box(false, 18);
        gtk_container_set_border_width(GTK_CONTAINER(content), 24);
        gtk_container_add(GTK_CONTAINER(scroll), content);
        add(main, scroll, true);
        status = label("正在连接本地服务…", "muted");
        gtk_widget_set_margin_start(status, 20);
        gtk_widget_set_margin_bottom(status, 10);
        add(main, status);
        on(instrumentBox, "changed", [this] {
            selected = chosen(instrumentBox);
            if (connected)
                syncRegistration();
            if (connected && (pageIndex == 1 || pageIndex == 2 || pageIndex == 4 || pageIndex == 9))
                render(pageIndex);
        });
        g_signal_connect(window, "delete-event",
                         G_CALLBACK((+[](GtkWidget *, GdkEvent *, gpointer u) -> gboolean {
                             auto t = static_cast<Terminal *>(u);
                             if (!t->writes)
                                 return FALSE;
                             t->footer("正在保存或同步，请等操作结束后再关闭窗口。");
                             return TRUE;
                         })),
                         this);
        on(window, "destroy", [this] {
            *life = false;
            stopping = true;
            stopMonitor();
            cv.notify_all();
            gtk_main_quit();
        });
        auto dispatch = [this](std::queue<Job> &jobs, LocalApi &client) {
            while (!stopping) {
                Job j;
                {
                    std::unique_lock lock(mutex);
                    cv.wait(lock, [this, &jobs] { return stopping || !jobs.empty(); });
                    if (stopping)
                        break;
                    j = std::move(jobs.front());
                    jobs.pop();
                }
                if (!j.global && !j.durable && j.revision != revision.load()) {
                    pending--;
                    continue;
                }
                auto result = new Completion{this, life, std::move(j), {}, {}};
                try {
                    result->data = result->job.work(client);
                } catch (const std::exception &e) {
                    result->error = e.what();
                }
                g_idle_add_full(
                    G_PRIORITY_DEFAULT,
                    +[](gpointer p) -> gboolean {
                        std::unique_ptr<Completion> r(static_cast<Completion *>(p));
                        if (!*r->life)
                            return G_SOURCE_REMOVE;
                        auto t = r->owner;
                        t->pending--;
                        if (r->job.durable)
                            --t->writes;
                        if (!r->job.global && r->job.revision != t->revision.load()) {
                            if (r->job.durable && !r->error.empty())
                                t->footer("后台操作失败 · " + r->error);
                            return G_SOURCE_REMOVE;
                        }
                        try {
                            if (!r->error.empty()) {
                                t->footer(r->error);
                                if (r->job.failed)
                                    r->job.failed(r->error);
                                if (t->testMode)
                                    t->testFailed = true;
                                if (t->testMode)
                                    std::cerr << "Desktop request: " << r->error << '\n';
                            } else {
                                t->footer("本地工作区 · 数据来源和分析日期可追溯");
                                r->job.done(r->data);
                                t->show();
                            }
                        } catch (const std::exception &e) {
                            t->footer(e.what());
                            if (t->testMode)
                                std::cerr << "Desktop view: " << e.what() << '\n';
                            if (t->testMode)
                                t->testFailed = true;
                        }
                        return G_SOURCE_REMOVE;
                    },
                    result, nullptr);
            }
        };
        worker = std::thread(dispatch, std::ref(queue), std::ref(api));
        brokerWorker = std::thread(dispatch, std::ref(brokerQueue), std::ref(brokerApi));
        request(
            [](LocalApi &a) {
                a.checkBackend();
                a.connect();
                return a.get("/api/instruments");
            },
            [this](const json &rows) {
                instruments = rows;
                for (auto &i : rows)
                    gtk_combo_box_text_append(
                        GTK_COMBO_BOX_TEXT(instrumentBox), i["id"].get<std::string>().c_str(),
                        (field(i, "symbol") + " · " + field(i, "name")).c_str());
                if (!rows.empty())
                    gtk_combo_box_set_active(GTK_COMBO_BOX(instrumentBox), 0);
                connected = true;
                render(0);
            },
            [this](const std::string &e) {
                clear(content);
                title("LOCAL CONNECTION", "后端连接失败", e);
                add(content, label("请通过 scripts/desktop.sh 启动。桌面界面仅连接本机 "
                                   "127.0.0.1，不连接其他设备的网关。"));
                add(content, button("重试连接", [this] {
                        request(
                            [](LocalApi &a) {
                                a.checkBackend();
                                a.connect();
                                return a.get("/api/instruments");
                            },
                            [this](const json &v) {
                                instruments = v;
                                reloadInstruments();
                                connected = true;
                                render(0);
                            },
                            {}, true);
                    }));
                show();
            },
            true);
        if (testMode)
            g_timeout_add(
                100,
                +[](gpointer p) -> gboolean {
                    auto t = static_cast<Terminal *>(p);
                    if (t->testFailed) {
                        gtk_widget_destroy(t->window);
                        return G_SOURCE_REMOVE;
                    }
                    if (!t->connected || t->pending.load() != 0)
                        return G_SOURCE_CONTINUE;
                    ++t->testPage;
                    if (t->testPage >= 10 && t->testPage <= 13 && !t->snapshot.empty()) {
                        auto file = t->snapshot;
                        t->snapshot = file + (t->testPage == 10   ? ".statements.png"
                                              : t->testPage == 11 ? ".performance.png"
                                              : t->testPage == 12 ? ".investment.png"
                                                                  : ".risk.png");
                        t->preview();
                        t->snapshot = file;
                    }
                    if (t->testPage == 14) {
                        if (!t->testLabelSaved || !t->testStrategyTabs) {
                            t->testFailed = true;
                            return G_SOURCE_CONTINUE;
                        }
                        if (!t->snapshot.empty()) {
                            auto file = t->snapshot;
                            for (auto [tab, view] :
                                 std::vector<std::pair<int, std::string>>{{1, "rolling"},
                                                                          {2, "matrix"},
                                                                          {5, "labels"},
                                                                          {0, "strategy"}}) {
                                gtk_notebook_set_current_page(GTK_NOTEBOOK(t->testStrategyTabs),
                                                              tab);
                                t->snapshot = file + "." + view + ".png";
                                t->preview();
                            }
                            t->snapshot = file;
                        }
                    }
                    if (t->testPage == 15) {
                        if (!t->testDriverTabs || !t->testScenarioRan) {
                            t->testFailed = true;
                            return G_SOURCE_CONTINUE;
                        }
                        if (!t->snapshot.empty()) {
                            auto file = t->snapshot;
                            for (auto [tab, view] :
                                 std::vector<std::pair<int, std::string>>{{1, "brinson"},
                                                                          {2, "factors"},
                                                                          {3, "stress"},
                                                                          {4, "impact"},
                                                                          {5, "influence"},
                                                                          {0, "drivers"}}) {
                                gtk_notebook_set_current_page(GTK_NOTEBOOK(t->testDriverTabs), tab);
                                t->snapshot = file + "." + view + ".png";
                                t->preview();
                            }
                            t->snapshot = file;
                        }
                    }
                    if (t->testPage < static_cast<int>(t->navButtons.size())) {
                        if (t->testPage == 12)
                            gtk_entry_set_text(GTK_ENTRY(t->dateBox), "2026-12-01");
                        t->render(t->testPage);
                        return G_SOURCE_CONTINUE;
                    }
                    if (t->testPage == static_cast<int>(t->navButtons.size())) {
                        if (!t->testBudgetTabs) {
                            t->testFailed = true;
                            return G_SOURCE_CONTINUE;
                        }
                        if (!t->snapshot.empty()) {
                            auto file = t->snapshot;
                            for (auto [tab, view] :
                                 std::vector<std::pair<int, std::string>>{{1, "tail"},
                                                                          {2, "factor-trend"},
                                                                          {3, "joint"},
                                                                          {4, "greeks"},
                                                                          {0, "budget"}}) {
                                gtk_notebook_set_current_page(GTK_NOTEBOOK(t->testBudgetTabs), tab);
                                t->snapshot = file + "." + view + ".png";
                                t->preview();
                            }
                            t->snapshot = file;
                        }
                        if (!t->marginVerified || !t->staleMarginDropped) {
                            std::cerr << "Desktop margin account switch failed\n";
                            t->testFailed = true;
                            return G_SOURCE_CONTINUE;
                        }
                        gtk_entry_set_text(GTK_ENTRY(t->dateBox), "2026-10-09");
                        t->render(1);
                        return G_SOURCE_CONTINUE;
                    }
                    t->preview();
                    t->testCompleted = true;
                    gtk_widget_destroy(t->window);
                    return G_SOURCE_REMOVE;
                },
                this);
    }
    ~Terminal() {
        *life = false;
        stopping = true;
        cv.notify_all();
        if (worker.joinable())
            worker.join();
        if (brokerWorker.joinable())
            brokerWorker.join();
    }
    void run() {
        gtk_widget_show_all(window);
        gtk_main();
    }
    bool failed() const {
        return testFailed || (testMode && !testCompleted);
    }
};
