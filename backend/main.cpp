#include "budget.hpp"
#include "core.hpp"
#include "drivers.hpp"
#include "environment.hpp"
#include "flex_history.hpp"
#include "ibkr.hpp"
#include "imports.hpp"
#include "investment.hpp"
#include "market.hpp"
#include "public_data.hpp"
#include "store.hpp"
#include "strategy_profile.hpp"
#include <filesystem>
#include <httplib.h>
#include <iostream>
#include <mutex>
#include <random>

using namespace reach;
static std::string default_root() {
    std::error_code ec;
    auto dir = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
    if (!ec && dir.filename() == "build" &&
        std::filesystem::exists(dir.parent_path() / "CMakeLists.txt"))
        return dir.parent_path().string();
    return ".";
}
std::string env(const char *key, std::string fallback = "") {
    auto p = std::getenv(key);
    return p ? p : fallback;
}
std::string read_file(const std::string &path) {
    std::ifstream f(path);
    require(bool(f), "Cannot open file: " + path);
    std::string s((std::istreambuf_iterator<char>(f)), {});
    require(s.size() <= 32 * 1024 * 1024, "File too large");
    return s;
}
json metrics(const json &data, const std::string &instrument, const std::string &asof,
             bool details = true) {
    auto research = fundamentals(data, instrument, asof, details);
    json ins;
    for (auto &i : data["instruments"])
        if (str(i, "id") == instrument)
            ins = i;
    require(!ins.is_null(), "Unknown instrument");
    auto c = str(ins, "currency");
    std::map<std::string, json> f;
    for (const auto &v : research["selected"]) {
        const auto key = str(v, "concept");
        const auto unit = key == "shares" ? "shares" : key == "eps_diluted" ? c + "/shares" : c;
        const bool instant = key == "shares" || key == "equity";
        if (str(v, "unit") == unit && str(v, "period_kind") == (instant ? "instant" : "annual"))
            f[key] = v;
    }
    json quote;
    for (auto &q : data["quotes"])
        if (str(q, "instrument") == instrument && str(q, "date") <= asof &&
            (quote.is_null() || std::make_pair(str(q, "date"), str(q, "id")) >
                                    std::make_pair(str(quote, "date"), str(quote, "id"))))
            quote = q;
    std::string lastSplit;
    for (const auto &s : data["splits"])
        if (str(s, "instrument") == instrument && str(s, "date") <= asof)
            lastSplit = std::max(lastSplit, str(s, "date"));
    const bool staleSplit = !quote.is_null() && str(quote, "date") < lastSplit;
    if (staleSplit)
        quote = nullptr;
    json out = {{"price", quote.is_null() ? json(nullptr) : json(number(dec(quote, "price")))},
                {"pe", nullptr},
                {"pb", nullptr},
                {"market_cap", nullptr},
                {"fcf_yield", nullptr},
                {"net_margin", nullptr},
                {"currency", c},
                {"warnings", json::array()}};
    if (staleSplit)
        out["warnings"].push_back("拆股后缺少新报价，已暂停价格估值。");
    for (auto key : {"shares", "eps_diluted"})
        if (f.contains(key) && str(f.at(key), "period_end") < lastSplit) {
            f.erase(key);
            out["warnings"].push_back(std::string("拆股后待核对每股口径 · ") + key);
        }
    auto annual = [&](const char *k) {
        return f.contains(k) && str(f[k], "period_kind") == "annual";
    };
    auto aligned = [&](const char *a, const char *b) {
        return annual(a) && annual(b) && f[a]["period_start"] == f[b]["period_start"] &&
               f[a]["period_end"] == f[b]["period_end"];
    };
    auto value = [&](const char *k) { return number(dec(f.at(k), "value")); };
    if (!quote.is_null()) {
        double p = number(dec(quote, "price"));
        if (annual("eps_diluted") && value("eps_diluted") > 0)
            out["pe"] = p / value("eps_diluted");
        if (f.contains("shares") && value("shares") > 0) {
            double cap = p * value("shares");
            out["market_cap"] = cap;
            if (f.contains("equity") && value("equity") > 0)
                out["pb"] = cap / value("equity");
            if (aligned("operating_cashflow", "capex"))
                out["fcf_yield"] = (value("operating_cashflow") - value("capex")) / cap;
        }
    }
    if (aligned("revenue", "net_income") && value("revenue") > 0)
        out["net_margin"] = value("net_income") / value("revenue");
    for (auto &[k, v] : f)
        if (days(str(v, "period_end"), asof) > 450)
            out["warnings"].push_back("Stale financial input: " + k);
    out["basis"] = "Annual reported facts; market cap uses latest disclosed "
                   "shares; OCF-capex "
                   "yield is not FCFF; ratios can mix price and report dates";
    research["metrics"] = out;
    research["instrument_info"] = ins;
    research["quote"] = quote;
    if (!quote.is_null() && days(str(quote, "date"), asof) > 4)
        research["metrics"]["warnings"].push_back("Price older than four calendar days");
    if (!details)
        return research;
    research["statements"] = financial_statements(research.at("history"), c, asof);
    for (auto kind : {"bars", "news", "notes", "valuations", "estimates"}) {
        research[kind] = json::array();
        for (auto &v : data[kind])
            if (v.value("instrument", "") == instrument &&
                v.value(kind == std::string("estimates") ? "published" : "date", asof) <= asof)
                research[kind].push_back(v);
    }
    std::sort(research["bars"].begin(), research["bars"].end(),
              [](auto &a, auto &b) { return str(a, "date") < str(b, "date"); });
    return research;
}
int main(int argc, char **argv) {
    try {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        std::string root = env("REACH_ROOT", default_root()),
                    dsn = env("REACH_DATABASE_URL", "dbname=reachterminal_live");
        Store store(dsn);
        auto mode = env("REACH_ENV", "user");
        workspace_environment(mode, store.database_name());
        std::string command = argc > 1 ? argv[1] : "serve";
        auto analyze = [&](const std::string &as_of) {
            date(as_of);
            require(mode == "test" || mode == "user", "Flex analysis unavailable in demo");
            auto [receipt, ledger] = store.investment_inputs(as_of);
            if (receipt.empty())
                return json::object();
            flex_account(mode, str(receipt, "account"));
            return investment_analysis(ledger, receipt, as_of);
        };
        auto risk_view = [&](const std::string &as_of, const RiskSettings &settings) {
            auto account = analyze(as_of);
            if (account.empty())
                return json::object();
            auto through = str(account, "through");
            return flex_risk(account, cached_reference(mode, root, settings.benchmark, through),
                             cached_reference(mode, root, settings.rate, through),
                             settings.flow_pct);
        };
        auto strategy_view = [&](const std::string &as_of, const StrategyOptions &options,
                                 const RiskSettings &settings) {
            date(as_of);
            require(mode == "test" || mode == "user", "Strategies unavailable in demo");
            auto [receipt, ledger] = store.investment_inputs(as_of);
            if (receipt.empty())
                return json::object();
            StrategyFiles files(mode, root, str(receipt, "account"));
            auto analysis = investment_analysis(ledger, receipt, as_of);
            if (analysis.empty())
                return json::object();
            auto through = str(analysis, "through");
            auto risk =
                flex_risk(analysis, cached_reference(mode, root, settings.benchmark, through),
                          cached_reference(mode, root, settings.rate, through), settings.flow_pct);
            auto profile = files.load();
            auto out = strategy_analysis(ledger, receipt, analysis, risk, options, profile);
            out["revision"] = files.revision(profile.labels);
            return out;
        };
        auto drivers_view = [&](const std::string &as_of, const DriverOptions &options) {
            date(as_of);
            require(mode == "test" || mode == "user", "Driver analysis unavailable in demo");
            auto [receipt, ledger] = store.investment_inputs(as_of);
            if (receipt.empty())
                return json::object();
            StrategyFiles files(mode, root, str(receipt, "account"));
            auto analysis = investment_analysis(ledger, receipt, as_of);
            if (analysis.empty())
                return json::object();
            auto through = str(analysis, "through");
            auto data = driver_cache(mode, root, through);
            return drivers_analysis(ledger, receipt, analysis, files.load(), data,
                                    cached_reference(mode, root, "NASDAQNQGIT", through), options);
        };
        auto budget_view = [&](const std::string &as_of, const budget::Settings &options) {
            date(as_of);
            require(mode == "test" || mode == "user", "Risk budgets unavailable in demo");
            auto [receipt, ledger] = store.investment_inputs(as_of);
            if (receipt.empty())
                return json::object();
            StrategyFiles files(mode, root, str(receipt, "account"));
            auto analysis = investment_analysis(ledger, receipt, as_of);
            if (analysis.empty())
                return json::object();
            auto through = str(analysis, "through");
            return budget::analyze(ledger, receipt, analysis, files.load(),
                                   driver_cache(mode, root, through),
                                   cached_reference(mode, root, "NASDAQNQGIT", through), options);
        };
        auto refresh = [&] {
            return refresh_references(
                mode, root, [&](const std::string &url) { return public_fetch(mode, url); });
        };
        if (command == "refresh-benchmarks") {
            require(argc == 2, "Usage: reachterminal refresh-benchmarks");
            auto update = refresh();
            std::cout << update.dump() << '\n';
            return std::all_of(update.begin(), update.end(),
                               [](const auto &v) { return v.at("updated") == true; })
                       ? 0
                       : 1;
        }
        if (command == "budget-flex") {
            require(argc <= 4 && (argc != 4 || std::string(argv[3]) == "-"),
                    "Usage: reachterminal budget-flex [DATE [-]]");
            json params = json::object();
            if (argc == 4) {
                std::string data(65537, '\0');
                std::cin.read(data.data(), static_cast<std::streamsize>(data.size()));
                require(std::cin.gcount() <= 65536, "Budget settings too large");
                data.resize(static_cast<size_t>(std::cin.gcount()));
                params = json::parse(data, nullptr, false);
            }
            std::cout << budget_view(argc >= 3 ? argv[2] : today(), budget::settings(params)).dump()
                      << '\n';
            return 0;
        }
        if (command == "drivers-flex") {
            require(argc <= 5,
                    "Usage: reachterminal drivers-flex [DATE [PERIOD [EQUITY_PERCENT]]]");
            json params = {{"period", argc >= 4 ? argv[3] : "ALL"}};
            if (argc == 5) {
                require(std::regex_match(argv[4], std::regex("0|[1-9][0-9]?|100")),
                        "Expected stock weight 0-100");
                params["equity_pct"] = std::stoi(argv[4]);
            }
            std::cout << drivers_view(argc >= 3 ? argv[2] : today(), driver_options(params)).dump()
                      << '\n';
            return 0;
        }
        if (command == "strategy-flex") {
            require(argc <= 8, "Usage: reachterminal strategy-flex [DATE [DIMENSION [WINDOW "
                               "[PERIOD [BENCHMARK [RATE]]]]]]");
            auto options =
                strategy_options(argc >= 4 ? argv[3] : "strategy", argc >= 6 ? argv[5] : "ALL",
                                 argc >= 5 ? argv[4] : "60");
            auto settings = risk_settings(argc >= 7 ? argv[6] : "NASDAQNQGIT",
                                          argc >= 8 ? argv[7] : "DGS3MO", "20");
            std::cout << strategy_view(argc >= 3 ? argv[2] : today(), options, settings).dump()
                      << '\n';
            return 0;
        }
        if (command == "risk-flex") {
            require(argc <= 6, "Usage: reachterminal risk-flex [DATE [NASDAQNQGIT|SP500 "
                               "[DGS3MO|ZERO [FLOW_PERCENT]]]]");
            auto settings =
                risk_settings(argc >= 4 ? argv[3] : "NASDAQNQGIT", argc >= 5 ? argv[4] : "DGS3MO",
                              argc >= 6 ? argv[5] : "20");
            std::cout << risk_view(argc >= 3 ? argv[2] : today(), settings).dump() << '\n';
            return 0;
        }
        // Read-only CLI is also usable against an existing read-only database.
        if (command == "analyze-flex") {
            require(argc <= 3, "Usage: reachterminal analyze-flex [YYYY-MM-DD]");
            std::cout << analyze(argc == 3 ? argv[2] : today()).dump() << '\n';
            return 0;
        }
        store.migrate(root);
        auto import_batch = [&](const json &batch) {
            user_batch(mode, batch);
            return store.import(batch);
        };
        if (command == "init") {
            std::cout << "Database ready\n";
            return 0;
        }
        if (command == "import" || command == "import-flex" || command == "import-sec") {
            require(argc >= 3, "Usage: reachterminal import|import-flex FILE; "
                               "import-sec FILE INSTRUMENT");
            auto body = read_file(argv[2]);
            json batch;
            if (command == "import-flex")
                batch = flex_import(body, mode);
            else if (command == "import-sec") {
                require(argc >= 4, "Instrument ID required");
                batch = sec_import(json::parse(body), argv[3]);
            } else
                batch = json::parse(body);
            std::cout << import_batch(batch).dump(2) << '\n';
            return 0;
        }
        if (command == "export") {
            std::cout << store.load().dump(2) << '\n';
            return 0;
        }
        require(command == "serve", "Unknown command");
        httplib::Server server;
        std::mutex mutex, gateway_mutex, reference_mutex;
        std::random_device rd;
        std::ostringstream tok;
        for (int i = 0; i < 8; ++i)
            tok << std::hex << rd();
        std::string token = tok.str();
        server.set_payload_max_length(32 * 1024 * 1024);
        server.set_read_timeout(10, 0);
        server.set_write_timeout(30, 0);
        server.set_keep_alive_max_count(20);
        std::string port = env("REACH_PORT", "8787");
        require(std::regex_match(port, std::regex("[0-9]{1,5}")) && std::stoi(port) > 0 &&
                    std::stoi(port) < 65536,
                "Invalid port");
        server.set_pre_routing_handler([&](const httplib::Request &req, httplib::Response &res) {
            auto host = req.get_header_value("Host");
            if (host != "127.0.0.1:" + port && host != "localhost:" + port) {
                res.status = 403;
                res.set_content("Invalid Host", "text/plain");
                return httplib::Server::HandlerResponse::Handled;
            }
            auto origin = req.get_header_value("Origin");
            if (!origin.empty() && origin != "http://127.0.0.1:" + port &&
                origin != "http://localhost:" + port) {
                res.status = 403;
                res.set_content("Cross-origin requests prohibited", "text/plain");
                return httplib::Server::HandlerResponse::Handled;
            }
            if (req.has_header("X-Reach-Environment") &&
                req.get_header_value("X-Reach-Environment") != mode) {
                res.status = 403;
                res.set_content("Workspace changed", "text/plain");
                return httplib::Server::HandlerResponse::Handled;
            }
            if (req.method != "GET" && req.method != "HEAD" &&
                req.get_header_value("X-Reach-Token") != token) {
                res.status = 403;
                res.set_content("Missing session token", "text/plain");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        server.set_post_routing_handler([](const auto &, auto &res) {
            res.set_header("X-Content-Type-Options", "nosniff");
            res.set_header("Referrer-Policy", "no-referrer");
            res.set_header("Content-Security-Policy",
                           "default-src 'self'; script-src 'self'; style-src 'self'; "
                           "img-src 'self' data:; "
                           "connect-src 'self'; frame-ancestors 'none'; object-src "
                           "'none'; base-uri 'none'");
            res.set_header("Cache-Control", "no-store");
        });
        auto route = [&](const std::string &path, bool post, auto fn) {
            auto handler = [&, fn, broker = path.starts_with("/api/ibkr/"),
                            references = path == "/api/benchmarks/refresh"](
                               const httplib::Request &req, httplib::Response &res) {
                try {
                    // Gateway reads have their own state and never touch libpq.
                    std::lock_guard<std::mutex> lock(broker       ? gateway_mutex
                                                     : references ? reference_mutex
                                                                  : mutex);
                    auto result = fn(req);
                    res.set_content(result.dump(), "application/json; charset=utf-8");
                } catch (const std::exception &e) {
                    res.status = 400;
                    res.set_content(json({{"error", e.what()}}).dump(),
                                    "application/json; charset=utf-8");
                }
            };
            if (post)
                server.Post(path, handler);
            else
                server.Get(path, handler);
        };
        auto asof = [](const auto &req) {
            auto d = req.has_param("as_of") ? req.get_param_value("as_of") : today();
            date(d);
            return d;
        };
        route("/api/session", false, [&](const auto &) {
            return json{{"token", token},
                        {"version", "0.1.0"},
                        {"mode", "local-read-only-broker"},
                        {"environment", mode}};
        });
        route("/api/health", false, [&](const auto &) {
            return json{{"ok", true},
                        {"api_revision", 9},
                        {"database", "PostgreSQL"},
                        {"environment", mode},
                        {"trading_enabled", false}};
        });
        route("/api/instruments", false,
              [&](const auto &) { return store.load({"instruments"})["instruments"]; });
        route("/api/portfolio", false,
              [&](const auto &req) { return portfolio(store.ledger(), asof(req), true); });
        route("/api/research", false, [&](const auto &req) {
            require(req.has_param("instrument"), "Instrument required");
            return metrics(store.load({"instruments", "quotes", "splits", "facts", "bars", "news",
                                       "notes", "valuations", "estimates"}),
                           req.get_param_value("instrument"), asof(req));
        });
        route("/api/peers", false, [&](const auto &req) {
            json out = json::array();
            auto data = store.load({"instruments", "quotes", "splits", "facts"});
            auto d = asof(req);
            for (auto &i : data["instruments"]) {
                auto m = metrics(data, str(i, "id"), d, false);
                out.push_back({{"instrument", i}, {"metrics", m["metrics"]}});
            }
            return out;
        });
        route("/api/news", false, [&](const auto &req) {
            json out = json::array();
            auto data = store.load({"news"});
            for (auto &n : data["news"])
                if (str(n, "date") <= asof(req))
                    out.push_back(n);
            std::sort(out.begin(), out.end(),
                      [](auto &a, auto &b) { return str(a, "date") > str(b, "date"); });
            return out;
        });
        route("/api/data", false, [&](const auto &) {
            auto d = store.load();
            json counts = json::object();
            bool demo = false;
            for (auto &k : collections) {
                counts[k] = d[k].size();
                for (auto &r : d[k])
                    if (r.value("source", "") == "Synthetic demo")
                        demo = true;
            }
            return json{{"environment", mode},
                        {"counts", counts},
                        {"demo_present", demo},
                        {"imports", store.runs()},
                        {"consensus", "User-supplied licensed records only; no "
                                      "bundled global consensus feed"},
                        {"margin", "On-demand IBKR totals, no house margin estimate"}};
        });
        route("/api/export", false, [&](const auto &) { return store.load(); });
        route("/api/import", true,
              [&](const auto &req) { return import_batch(json::parse(req.body)); });
        route("/api/demo", true, [&](const auto &) {
            require(mode != "user", "Demo import disabled in user workspace");
            auto data = store.load();
            for (auto &k : collections)
                require(data[k].empty(), "Demo can only load into an empty database; keep real and "
                                         "synthetic data separate");
            return import_batch(json::parse(read_file(root + "/examples/demo.json")));
        });
        route("/api/import/flex", true,
              [&](const auto &req) { return import_batch(flex_import(req.body, mode)); });
        route("/api/flex/history", true, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode && mode != "demo",
                    "Daily Flex requires an explicit user or test workspace");
            auto request = json::parse(req.body, nullptr, false);
            require(request.is_object() && request.contains("documents") &&
                        (!request.contains("apply") || request.at("apply").is_boolean()),
                    "Invalid Flex history request");
            auto batch = flex_history(request.at("documents"), mode);
            user_batch(mode, batch);
            const auto &doc = batch.at("raw_sources").at(0).at("document");
            auto reply = doc.at("summary");
            bool apply = request.value("apply", false);
            reply["applied"] = apply;
            if (apply)
                reply.update(store.import(batch, true));
            else
                store.preview_history(batch);
            return reply;
        });
        route("/api/flex/review", false,
              [&](const auto &req) { return store.flex_review(asof(req)); });
        route("/api/flex/performance", false, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode,
                    "Explicit Flex workspace required");
            return analyze(asof(req));
        });
        route("/api/flex/risk", false, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode,
                    "Explicit Flex workspace required");
            for (const auto &[key, _] : req.params)
                require(
                    (key == "as_of" || key == "benchmark" || key == "rate" || key == "flow_pct") &&
                        req.get_param_value_count(key) == 1,
                    "Invalid risk parameter");
            auto param = [&](const char *name, const char *fallback) {
                return req.has_param(name) ? req.get_param_value(name) : std::string(fallback);
            };
            return risk_view(asof(req),
                             risk_settings(param("benchmark", "NASDAQNQGIT"),
                                           param("rate", "DGS3MO"), param("flow_pct", "20")));
        });
        route("/api/flex/budget", true, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode &&
                        req.target.find('?') == std::string::npos && req.body.size() <= 65536,
                    "Expected local budget inputs");
            auto params = json::parse(req.body, nullptr, false);
            auto day = str(params, "as_of");
            params.erase("as_of");
            return budget_view(day, budget::settings(params));
        });
        route("/api/flex/drivers", true, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode && req.params.empty() &&
                        req.body.size() <= 32768,
                    "Expected local driver analysis request");
            auto options = json::parse(req.body, nullptr, false);
            auto day = str(options, "as_of");
            options.erase("as_of");
            return drivers_view(day, driver_options(options));
        });
        route("/api/flex/strategy", false, [&](const httplib::Request &req) {
            // Some cpp-httplib builds collapse identical key/value pairs.
            if (req.target.find('?') != std::string::npos)
                require(req.params.size() == 1 + static_cast<size_t>(std::count(
                                                     req.target.begin(), req.target.end(), '&')),
                        "Invalid or duplicate strategy query");
            require(req.get_header_value("X-Reach-Environment") == mode,
                    "Explicit Flex workspace required");
            for (const auto &[key, _] : req.params)
                require((key == "as_of" || key == "dimension" || key == "period" ||
                         key == "window" || key == "benchmark" || key == "rate") &&
                            req.get_param_value_count(key) == 1,
                        "Invalid strategy parameter");
            auto param = [&](const char *key, const char *fallback) {
                return req.has_param(key) ? req.get_param_value(key) : std::string(fallback);
            };
            return strategy_view(
                asof(req),
                strategy_options(param("dimension", "strategy"), param("period", "ALL"),
                                 param("window", "60")),
                risk_settings(param("benchmark", "NASDAQNQGIT"), param("rate", "DGS3MO"), "20"));
        });
        route("/api/flex/strategy/label", true, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode &&
                        (mode == "test" || mode == "user") && req.params.empty() &&
                        req.body.size() <= 2048,
                    "Expected a local strategy label request");
            auto body = json::parse(req.body, nullptr, false);
            auto day = str(body, "as_of");
            date(day);
            auto [receipt, ledger] = store.investment_inputs(day);
            auto owner = str(receipt, "account");
            return StrategyFiles(mode, root, owner).update(body, ledger, owner);
        });
        route("/api/benchmarks/refresh", true, [&](const httplib::Request &req) {
            require(req.get_header_value("X-Reach-Environment") == mode && req.params.empty() &&
                        json::parse(req.body, nullptr, false) == json::object(),
                    "Expected workspace and empty benchmark request");
            return refresh();
        });
        route("/api/import/sec", true, [&](const auto &req) {
            require(req.has_param("instrument"), "Instrument required");
            return import_batch(
                sec_import(json::parse(req.body), req.get_param_value("instrument")));
        });
        route("/api/sec/reindex", true, [&](const auto &req) {
            const auto body = json::parse(req.body);
            auto instrument = str(body, "instrument");
            auto data = store.load({"instruments", "facts"});
            std::string cik;
            for (const auto &ins : data.at("instruments"))
                if (str(ins, "id") == instrument)
                    cik = ins.value("sec_cik", "");
            require(!cik.empty(), "请先为当前标的登记 SEC CIK。");
            auto docs = store.archived_sec(cik);
            require(!docs.empty(), "本机还没有该公司的 SEC 存档，请先导入或抓取财报。");
            json update = {{"facts", json::array()}};
            std::map<std::string, const json *> known;
            for (const auto &fact : data.at("facts"))
                known.emplace(str(fact, "id"), &fact);
            std::set<std::string> added;
            for (const auto &doc : docs) {
                auto parsed = sec_import(doc, instrument);
                for (const auto &f : parsed.at("facts")) {
                    require(std::stoull(str(f, "entity_cik")) == std::stoull(cik),
                            "Archived SEC document has a different CIK");
                    auto key = str(f, "id");
                    if (auto it = known.find(key); it != known.end()) {
                        require(*it->second == f, "Conflicting archived SEC fact");
                    } else if (added.insert(key).second)
                        update.at("facts").push_back(f);
                }
            }
            user_batch(mode, update);
            bool apply = body.value("apply", false);
            int inserted = 0;
            if (!added.empty()) {
                if (apply)
                    inserted = import_batch(update).at("inserted").get<int>();
                else
                    merge_data(std::move(data), update);
            }
            return json{{"documents", docs.size()},
                        {"available", added.size()},
                        {"inserted", inserted},
                        {"applied", apply}};
        });
        std::chrono::steady_clock::time_point lastfetch{};
        route("/api/sec/fetch", true, [&](const auto &req) {
            require(mode == "user", "External SEC requests disabled outside user workspace");
            auto v = json::parse(req.body);
            require(std::chrono::steady_clock::now() - lastfetch > std::chrono::seconds(2),
                    "Wait two seconds between SEC fetches");
            lastfetch = std::chrono::steady_clock::now();
            auto data = store.load({"instruments"});
            bool bound = false;
            for (auto &i : data["instruments"]) {
                require(!str(i, "id").starts_with("demo:"), "Use a separate real-data database");
                if (str(i, "id") == str(v, "instrument") && i.contains("sec_cik"))
                    bound = std::stoull(str(i, "sec_cik")) == std::stoull(str(v, "cik"));
            }
            require(bound, "Registered SEC CIK must match requested CIK");
            auto raw = json::parse(fetch_sec(str(v, "cik"), env("REACH_SEC_USER_AGENT")));
            return import_batch(sec_import(raw, str(v, "instrument")));
        });
        route("/api/providers", false, [&](const auto &) {
            return json{{"sec_configured", !env("REACH_SEC_USER_AGENT").empty()},
                        {"alpha_mode",
                         env("REACH_ALPHA_API_KEY").empty() ? "IBM public trial" : "personal key"},
                        {"daily_scope", "US/USD raw daily, compact 100 sessions; not realtime"}};
        });
        std::chrono::steady_clock::time_point last_daily{};
        route("/api/market/daily", true, [&](const auto &req) {
            require(mode == "user", "External daily requests disabled outside user workspace");
            auto v = json::parse(req.body);
            auto data = store.load({"instruments"});
            for (auto &r : data["instruments"])
                require(!str(r, "id").starts_with("demo:"), "Use a separate real-data database");
            json ins;
            for (auto &i : data["instruments"])
                if (str(i, "id") == str(v, "instrument"))
                    ins = i;
            require(!ins.is_null(), "Register the instrument first");
            require(supports_alpha_daily(ins), "US/USD only");
            require(std::chrono::steady_clock::now() - last_daily > std::chrono::seconds(15),
                    "Wait 15 seconds between daily requests; provider daily quotas "
                    "also apply");
            last_daily = std::chrono::steady_clock::now();
            auto raw = json::parse(
                fetch_alpha_daily(str(ins, "symbol"), env("REACH_ALPHA_API_KEY", "demo")));
            auto batch = alpha_daily_import(raw, ins);
            auto result = import_batch(batch);
            result["latest"] = batch["raw_sources"][0]["date"];
            return result;
        });
        Ibkr ibkr(root, mode);
        route("/api/ibkr/settings", false, [&](const auto &) { return ibkr.settings(); });
        route("/api/ibkr/settings", true, [&](const auto &req) {
            ibkr.save(json::parse(req.body));
            return ibkr.settings();
        });
        route("/api/ibkr/accounts", true, [&](const auto &) { return ibkr.accounts(); });
        route("/api/ibkr/margin", true,
              [&](const auto &req) { return ibkr.margin(str(json::parse(req.body), "account")); });
        route("/api/ibkr/logout", true, [&](const auto &) { return ibkr.logout(); });
        route("/api/ibkr/connect-market", true,
              [&](const auto &) { return ibkr.connect_market(); });
        route("/api/ibkr/connection", true, [&](const auto &) { return ibkr.connection(); });
        route("/api/ibkr/status", true, [&](const auto &) { return ibkr.status(); });
        route("/api/ibkr/prepare", true, [&](const auto &) {
            ibkr.prepare();
            return json{{"ok", true}};
        });
        route("/api/ibkr/search", true, [&](const auto &req) {
            auto v = json::parse(req.body);
            return ibkr.search(str(v, "query"), v.value("by_name", false));
        });
        route("/api/ibkr/detail", true, [&](const auto &req) {
            return ibkr.detail(ibkr_conid(json::parse(req.body).at("conid")));
        });
        route("/api/ibkr/snapshot", true, [&](const auto &req) {
            return ibkr.snapshot(ibkr_conid(json::parse(req.body).at("conid")));
        });
        route("/api/ibkr/history", true, [&](const auto &req) {
            return ibkr.history(ibkr_conid(json::parse(req.body).at("conid")));
        });
        route("/api/hedge/analyze", true,
              [&](const auto &req) { return hedge_book(json::parse(req.body)); });
        route("/api/hedge/models", false, [&](const auto &req) {
            json rows = json::array();
            auto data = store.load({"hedge_models"});
            for (auto &v : data["hedge_models"])
                if (str(v, "date") <= asof(req))
                    rows.push_back(v);
            return rows;
        });
        route("/api/hedge/models", true, [&](const auto &req) {
            auto v = json::parse(req.body);
            v["result"] = hedge_book(v.at("assumptions"));
            v["id"] = "hedge-" + hash(v.dump() + std::to_string(epoch_ms()));
            return import_batch(json{{"hedge_models", json::array({v})}});
        });
        route("/api/macro", false, [&](const auto &req) {
            return macro_view(store.load({"macro_observations"}), asof(req));
        });
        auto last_public = std::chrono::steady_clock::time_point{};
        auto public_pacing = [&]() {
            auto now = std::chrono::steady_clock::now();
            require(now - last_public > std::chrono::seconds(2),
                    "Public source pacing: wait two seconds");
            last_public = now;
        };
        route("/api/macro/fetch", true, [&](const auto &req) {
            auto v = json::parse(req.body);
            auto c = str(v, "country"), i = str(v, "indicator");
            auto url = worldbank_url(c, i);
            require(mode == "user", "Public fetch disabled outside user workspace");
            public_pacing();
            auto raw = json::parse(public_fetch(mode, url));
            return import_batch(worldbank_import(raw, c, i, epoch_ms()));
        });
        route("/api/news/fetch", true, [&](const auto &) {
            require(mode == "user", "Public fetch disabled outside user workspace");
            public_pacing();
            return import_batch(fed_news_import(
                public_fetch(mode, "https://www.federalreserve.gov/feeds/press_all.xml")));
        });
        route("/api/dcf", true, [&](const auto &req) { return dcf(json::parse(req.body)); });
        route("/api/dcf/sensitivity", true,
              [&](const auto &req) { return dcf_grid(json::parse(req.body)); });
        route("/api/stress", true, [&](const auto &req) {
            auto v = json::parse(req.body);
            return stress(portfolio(store.ledger(), v.value("as_of", today())), v);
        });
        route("/api/notes", true, [&](const auto &req) {
            auto v = json::parse(req.body);
            v["id"] =
                "note-" +
                hash(v.dump() +
                     std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
            return import_batch(json{{"notes", json::array({v})}});
        });
        route("/api/valuations", true, [&](const auto &req) {
            auto v = json::parse(req.body);
            auto result = dcf(v.at("assumptions"));
            v["result"] = result;
            v["id"] =
                "valuation-" +
                hash(v.dump() +
                     std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
            return import_batch(json{{"valuations", json::array({v})}});
        });
        for (auto path :
             {"/", "/index.html", "/app.js", "/release.js", "/gateway-session.js", "/style.css"})
            server.Get(path, [path](const httplib::Request &, httplib::Response &res) {
                auto asset = assets::find(path);
                res.set_content(asset->body.data(), asset->body.size(), std::string(asset->mime));
            });
        std::cout << "ReachTerminal 0.1.0 · http://127.0.0.1:" << port
                  << " · PostgreSQL · no broker order endpoints" << std::endl;
        require(server.listen("127.0.0.1", std::stoi(port)), "Cannot bind local port");
    } catch (const std::exception &e) {
        std::cerr << "ReachTerminal: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
