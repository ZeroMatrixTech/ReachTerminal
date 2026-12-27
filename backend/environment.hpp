#pragma once
#include "core.hpp"
namespace reach {
inline void workspace_environment(const std::string &mode, const std::string &database) {
    require(mode == "user" || mode == "test" || mode == "demo", "Invalid REACH_ENV");
    require(mode != "demo" || database == "reachterminal" ||
                database.starts_with("reachterminal_demo_"),
            "Demo runtime requires a demo database");
    require(mode != "user" ||
                (database != "reachterminal" && !database.starts_with("reachterminal_demo_")),
            "User runtime cannot use the default demo database");
    require((mode == "test") == database.starts_with("reachterminal_test_"),
            "Test runtime requires a dedicated reachterminal_test_* database; user/demo cannot use "
            "test databases");
}
inline void gateway_environment(const std::string &mode, int port) {
    require(mode == "user" || mode == "test", "Gateway disabled in demo workspace");
    require(mode == "test" ? port == 5001 : port != 5001,
            "Mock Gateway is reserved on localhost:5001; real and test Gateways cannot be mixed");
}
inline void flex_account(const std::string &mode, const std::string &account) {
    static const std::regex live("[A-Z]{1,3}[0-9]{4,16}");
    static const std::regex sample("A|TEST_[A-Za-z0-9_-]+");
    require(mode == "user"
                ? std::regex_match(account, live) && !account.starts_with("DU")
                : (mode == "demo" || mode == "test") && std::regex_match(account, sample),
            "Flex account is not permitted in this workspace");
}
inline void user_batch(const std::string &mode, const json &batch) {
    for (auto it = batch.begin(); it != batch.end(); ++it)
        if (it.value().is_array())
            for (auto &r : it.value()) {
                if (r.value("source", std::string()).starts_with("IBKR Flex") ||
                    r.value("source_url", std::string()).starts_with("manual:ibkr-flex")) {
                    if (r.contains("account"))
                        flex_account(mode, str(r, "account"));
                    else if (it.key() == "trades" || it.key() == "cashflows" ||
                             it.key() == "reconciliations" || it.key() == "raw_sources")
                        throw std::runtime_error("Missing Flex workspace identity");
                }
                if (mode != "user")
                    continue;
                require(r.value("source", std::string()) != "Synthetic demo" &&
                            r.value("source", std::string()) != "Synthetic test" &&
                            !r.value("source_url", std::string()).starts_with("demo:") &&
                            r.value("status", std::string()) != "demo" &&
                            !r.value("id", std::string()).starts_with("test:") &&
                            !r.value("id", std::string()).starts_with("demo:"),
                        "Synthetic demo data prohibited in user workspace");
            }
}
} // namespace reach
