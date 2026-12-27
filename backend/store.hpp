#pragma once
#include "core.hpp"
#include "embedded_assets.hpp"
#include <fstream>
#include <initializer_list>
#include <libpq-fe.h>
#include <memory>
#include <string_view>

namespace reach {
class Store {
    std::unique_ptr<PGconn, decltype(&PQfinish)> conn;
    using Result = std::unique_ptr<PGresult, decltype(&PQclear)>;
    Result query(const std::string &sql, const std::vector<std::string> &params = {}) {
        std::vector<const char *> p;
        for (auto &s : params)
            p.push_back(s.c_str());
        Result r(params.empty() ? PQexec(conn.get(), sql.c_str())
                                : PQexecParams(conn.get(), sql.c_str(), static_cast<int>(p.size()),
                                               nullptr, p.data(), nullptr, nullptr, 0),
                 PQclear);
        require(bool(r), "Database query failed");
        auto status = PQresultStatus(r.get());
        require(status == PGRES_COMMAND_OK || status == PGRES_TUPLES_OK,
                std::string("Database operation failed: ") + PQresultErrorMessage(r.get()));
        return r;
    }

  public:
    explicit Store(const std::string &dsn) : conn(PQconnectdb(dsn.c_str()), PQfinish) {
        require(conn && PQstatus(conn.get()) == CONNECTION_OK,
                "PostgreSQL connection failed; check REACH_DATABASE_URL");
    }
    std::string database_name() const {
        return PQdb(conn.get());
    }
    void migrate(const std::string &) {
        query(std::string(assets::schema()));
    }
    json load(std::initializer_list<std::string_view> requested = {}) {
        bool own_transaction = PQtransactionStatus(conn.get()) == PQTRANS_IDLE;
        if (own_transaction)
            query("BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY");
        try {
            json d = empty_data();
            for (auto &k : collections) {
                if (requested.size() &&
                    std::find(requested.begin(), requested.end(), k) == requested.end())
                    continue;
                auto r = query("SELECT payload::text FROM " + k + " ORDER BY id");
                for (int i = 0; i < PQntuples(r.get()); ++i)
                    d[k].push_back(json::parse(PQgetvalue(r.get(), i, 0)));
            }
            if (own_transaction)
                query("COMMIT");
            return d;
        } catch (...) {
            if (own_transaction) {
                auto r = PQexec(conn.get(), "ROLLBACK");
                if (r)
                    PQclear(r);
            }
            throw;
        }
    }
    json ledger() {
        return load(
            {"instruments", "trades", "cashflows", "splits", "quotes", "fx", "reconciliations"});
    }
    // Restrict replay to existing SEC documents for this issuer. Never load broker exports here.
    json archived_sec(const std::string &cik) {
        auto r = query("SELECT payload->'document' FROM raw_sources "
                       "WHERE payload->>'source'='SEC CompanyFacts' AND id LIKE 'sec-raw-%' "
                       "AND ltrim(payload->>'entity_cik','0')=ltrim($1::text,'0') ORDER BY id",
                       {cik});
        json docs = json::array();
        for (int i = 0; i < PQntuples(r.get()); ++i)
            docs.push_back(json::parse(PQgetvalue(r.get(), i, 0)));
        return docs;
    }
    json flex_review(const std::string &as_of) {
        auto r = query("SELECT payload->'document' FROM raw_sources WHERE "
                       "payload->>'source'='IBKR Flex history' AND id LIKE 'flex-history-%' "
                       "AND payload->>'date' <= $1 ORDER BY payload->>'date' DESC LIMIT 1",
                       {as_of});
        if (!PQntuples(r.get()))
            return json::object();
        return json::parse(PQgetvalue(r.get(), 0, 0));
    }
    // Load only one daily Flex account, excluding manual entries, older adapters,
    // unrelated research data and any events after the requested close.
    std::pair<json, json> investment_inputs(const std::string &as_of) {
        query("BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY");
        try {
            json receipt = json::object(), ledger = empty_data();
            auto r = query("SELECT payload::text FROM raw_sources WHERE "
                           "payload->>'source'='IBKR Flex history' AND id LIKE 'flex-history-%' "
                           "AND payload->'document'->'summary'->>'from'<=$1 "
                           "ORDER BY payload->>'date' DESC LIMIT 1",
                           {as_of});
            if (PQntuples(r.get())) {
                receipt = json::parse(PQgetvalue(r.get(), 0, 0));
                const auto owner = str(receipt, "account"),
                           until = std::min(as_of, str(receipt, "date"));
                for (std::string kind :
                     {"trades", "cashflows", "reconciliations", "quotes", "fx"}) {
                    auto rows = query("SELECT payload::text FROM " + kind +
                                          " WHERE payload->>'account'=$1 "
                                          "AND payload->>'source'='IBKR Flex history' AND "
                                          "payload->>'date'<=$2 ORDER BY id",
                                      {owner, until});
                    for (int i = 0; i < PQntuples(rows.get()); ++i)
                        ledger[kind].push_back(json::parse(PQgetvalue(rows.get(), i, 0)));
                }
                auto ins = query("SELECT payload::text FROM instruments WHERE id IN (SELECT "
                                 "payload->>'instrument' FROM trades "
                                 "WHERE payload->>'account'=$1 AND payload->>'source'='IBKR Flex "
                                 "history' AND payload->>'date'<=$2)",
                                 {owner, until});
                for (int i = 0; i < PQntuples(ins.get()); ++i)
                    ledger["instruments"].push_back(json::parse(PQgetvalue(ins.get(), i, 0)));
            }
            query("COMMIT");
            return {std::move(receipt), std::move(ledger)};
        } catch (...) {
            if (auto r = PQexec(conn.get(), "ROLLBACK"))
                PQclear(r);
            throw;
        }
    }
    // Never stack two versions of an account's history. A longer export must
    // include the old immutable events, even when a correction changed their IDs.
    static void history_scope(const json &current, const json &batch) {
        const auto owner = str(batch.at("raw_sources").at(0), "account");
        for (auto kind : {"trades", "cashflows", "reconciliations", "splits"}) {
            std::set<std::string> ids;
            for (const auto &row : batch.at(kind))
                ids.insert(str(row, "id"));
            for (const auto &row : current.at(kind)) {
                if (str(row, "account") == owner)
                    require(ids.contains(str(row, "id")),
                            "History conflicts with existing account events");
                else
                    require(row.value("source", "") != "IBKR Flex history",
                            "Use a separate workspace for another Flex account");
            }
        }
    }
    void preview_history(const json &batch) {
        auto current = ledger();
        history_scope(current, batch);
        portfolio(merge_data(std::move(current), batch), "2200-12-31");
    }
    json import(const json &batch, bool history = false) {
        query("BEGIN ISOLATION LEVEL READ COMMITTED");
        try {
            query("SELECT pg_advisory_xact_lock(736283192)");
            auto current = load();
            if (history)
                history_scope(current, batch);
            auto merged = merge_data(current, batch);
            // Replay the complete ledger before any write: reject oversells even when importing old
            // events.
            portfolio(merged, "2200-12-31");
            int inserted = 0, duplicates = 0;
            for (auto &k : collections)
                if (batch.contains(k))
                    for (auto &v : batch[k]) {
                        auto r = query("INSERT INTO " + k +
                                           "(id,payload) VALUES ($1,$2::jsonb) ON CONFLICT(id) DO "
                                           "NOTHING RETURNING id",
                                       {str(v, "id"), v.dump()});
                        if (PQntuples(r.get()))
                            ++inserted;
                        else
                            ++duplicates;
                    }
            query("INSERT INTO import_runs(record_count,duplicate_count,collections) VALUES "
                  "($1::int,$2::int,$3::jsonb)",
                  {std::to_string(inserted), std::to_string(duplicates), [&] {
                       json a = json::array();
                       for (auto it = batch.begin(); it != batch.end(); ++it)
                           a.push_back(it.key());
                       return a.dump();
                   }()});
            query("COMMIT");
            return {{"inserted", inserted}, {"duplicates", duplicates}};
        } catch (...) {
            auto rollback = PQexec(conn.get(), "ROLLBACK");
            if (rollback)
                PQclear(rollback);
            throw;
        }
    }
    json runs() {
        auto r = query("SELECT id,created_at::text,record_count,duplicate_count FROM import_runs "
                       "ORDER BY id DESC LIMIT 20");
        json out = json::array();
        for (int i = 0; i < PQntuples(r.get()); ++i)
            out.push_back({{"id", PQgetvalue(r.get(), i, 0)},
                           {"created_at", PQgetvalue(r.get(), i, 1)},
                           {"inserted", std::stoi(PQgetvalue(r.get(), i, 2))},
                           {"duplicates", std::stoi(PQgetvalue(r.get(), i, 3))}});
        return out;
    }
};
} // namespace reach
