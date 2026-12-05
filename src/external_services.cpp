#include "chat/external_services.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <utility>

#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
#include <libpq-fe.h>
#include <hiredis/hiredis.h>
#endif

namespace chat {

namespace {

std::string env_value(const char* name) {
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string{value};
}

int env_port(const char* name, int fallback) {
    const std::string value = env_value(name);
    if (value.empty()) return fallback;
    try {
        const int parsed = std::stoi(value);
        return parsed > 0 && parsed <= 65535 ? parsed : fallback;
    } catch (...) {
        return fallback;
    }
}

} // namespace

struct ExternalServices::Impl {
    std::string node_id;
    std::string postgres_dsn;
    std::string redis_host;
    int redis_port{6379};
    std::string redis_password;
    int redis_db{0};

    mutable std::mutex mutex;
    ExternalServiceStatus status;
    std::unordered_set<std::string> online_users;
    std::atomic<bool> running{false};
    std::thread presence_thread;

#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    PGconn* postgres{nullptr};
    redisContext* redis{nullptr};

    void close_postgres() {
        if (postgres != nullptr) {
            PQfinish(postgres);
            postgres = nullptr;
        }
        status.postgres_ready = false;
    }

    void close_redis() {
        if (redis != nullptr) {
            redisFree(redis);
            redis = nullptr;
        }
        status.redis_ready = false;
    }

    bool ensure_postgres() {
        if (!status.postgres_configured) return false;
        if (postgres != nullptr && PQstatus(postgres) == CONNECTION_OK) return true;
        close_postgres();
        postgres = PQconnectdb(postgres_dsn.c_str());
        if (postgres == nullptr || PQstatus(postgres) != CONNECTION_OK) {
            status.postgres_error = postgres == nullptr
                ? "PQconnectdb returned null"
                : PQerrorMessage(postgres);
            close_postgres();
            return false;
        }
        constexpr const char* schema_sql = R"(
            BEGIN;
            SELECT pg_advisory_xact_lock(629147819, 1);
            CREATE TABLE IF NOT EXISTS chatroom_events (
                event_id TEXT PRIMARY KEY,
                origin_node_id TEXT NOT NULL,
                event_type TEXT NOT NULL,
                payload JSONB NOT NULL,
                created_at BIGINT NOT NULL,
                received_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
            );
            CREATE INDEX IF NOT EXISTS idx_chatroom_events_created_at
                ON chatroom_events(created_at);
            CREATE TABLE IF NOT EXISTS chatroom_messages (
                msg_id TEXT PRIMARY KEY,
                message_type TEXT NOT NULL,
                from_user TEXT NOT NULL,
                to_user TEXT,
                group_name TEXT,
                channel TEXT NOT NULL,
                payload JSONB NOT NULL,
                message_ts BIGINT NOT NULL,
                is_recalled BOOLEAN NOT NULL DEFAULT FALSE,
                updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
            );
            CREATE INDEX IF NOT EXISTS idx_chatroom_messages_ts
                ON chatroom_messages(message_ts DESC);
            CREATE INDEX IF NOT EXISTS idx_chatroom_messages_recipient
                ON chatroom_messages(to_user, message_ts DESC);
            CREATE INDEX IF NOT EXISTS idx_chatroom_messages_group
                ON chatroom_messages(group_name, message_ts DESC);
            CREATE TABLE IF NOT EXISTS chatroom_accounts (
                username TEXT PRIMARY KEY,
                password_hash TEXT NOT NULL,
                salt TEXT NOT NULL,
                recovery_key_hash TEXT NOT NULL,
                created_at BIGINT NOT NULL,
                last_login BIGINT NOT NULL,
                is_deleted BOOLEAN NOT NULL DEFAULT FALSE,
                updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
            );
            ALTER TABLE chatroom_accounts
                ADD COLUMN IF NOT EXISTS is_deleted BOOLEAN NOT NULL DEFAULT FALSE;
            CREATE INDEX IF NOT EXISTS idx_chatroom_accounts_last_login
                ON chatroom_accounts(last_login DESC);
            COMMIT;
        )";
        PGresult* result = PQexec(postgres, schema_sql);
        const bool ok = result != nullptr &&
            (PQresultStatus(result) == PGRES_COMMAND_OK ||
             PQresultStatus(result) == PGRES_TUPLES_OK);
        if (!ok) status.postgres_error = PQerrorMessage(postgres);
        if (result != nullptr) PQclear(result);
        if (!ok) {
            close_postgres();
            return false;
        }
        status.postgres_ready = true;
        status.postgres_error.clear();
        return true;
    }

    bool ensure_redis() {
        if (!status.redis_configured) return false;
        if (redis != nullptr && redis->err == 0) return true;
        close_redis();
        timeval timeout{1, 500000};
        redis = redisConnectWithTimeout(redis_host.c_str(), redis_port, timeout);
        if (redis == nullptr || redis->err != 0) {
            status.redis_error = redis == nullptr ? "redisConnect returned null" : redis->errstr;
            close_redis();
            return false;
        }
        auto run_status_command = [this](const char* format, auto... args) {
            redisReply* reply = static_cast<redisReply*>(redisCommand(redis, format, args...));
            const bool ok = reply != nullptr && reply->type != REDIS_REPLY_ERROR;
            if (!ok) {
                status.redis_error = reply != nullptr && reply->str != nullptr
                    ? reply->str : "Redis command failed";
            }
            if (reply != nullptr) freeReplyObject(reply);
            return ok;
        };
        if (!redis_password.empty() &&
            !run_status_command("AUTH %b", redis_password.data(), redis_password.size())) {
            close_redis();
            return false;
        }
        if (redis_db != 0 && !run_status_command("SELECT %d", redis_db)) {
            close_redis();
            return false;
        }
        if (!run_status_command("PING")) {
            close_redis();
            return false;
        }
        status.redis_ready = true;
        status.redis_error.clear();
        return true;
    }

    bool claim_presence(const std::string& username) {
        if (!ensure_redis()) return false;
        const std::string key = "chatroom:presence:" + username;
        redisReply* reply = static_cast<redisReply*>(redisCommand(
            redis, "SET %b %b NX EX 60", key.data(), key.size(),
            node_id.data(), node_id.size()));
        const bool ok = reply != nullptr && reply->type == REDIS_REPLY_STATUS;
        if (reply != nullptr) freeReplyObject(reply);
        return ok;
    }

    bool refresh_presence(const std::string& username) {
        if (!ensure_redis()) return false;
        const std::string key = "chatroom:presence:" + username;
        constexpr const char* script =
            "if redis.call('GET', KEYS[1]) == ARGV[1] then "
            "return redis.call('EXPIRE', KEYS[1], 60) else return 0 end";
        redisReply* reply = static_cast<redisReply*>(redisCommand(
            redis, "EVAL %s 1 %b %b", script, key.data(), key.size(),
            node_id.data(), node_id.size()));
        const bool ok = reply != nullptr && reply->type == REDIS_REPLY_INTEGER &&
                        reply->integer == 1;
        if (reply != nullptr) freeReplyObject(reply);
        return ok;
    }

    void release_presence(const std::string& username) {
        if (!ensure_redis()) return;
        const std::string key = "chatroom:presence:" + username;
        constexpr const char* script =
            "if redis.call('GET', KEYS[1]) == ARGV[1] then "
            "return redis.call('DEL', KEYS[1]) else return 0 end";
        redisReply* reply = static_cast<redisReply*>(redisCommand(
            redis, "EVAL %s 1 %b %b", script, key.data(), key.size(),
            node_id.data(), node_id.size()));
        if (reply != nullptr) freeReplyObject(reply);
    }
#endif
};

ExternalServices::ExternalServices() : impl_(std::make_unique<Impl>()) {}

ExternalServices::~ExternalServices() {
    stop();
}

void ExternalServices::configure_from_environment(const std::string& node_id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->node_id = node_id;
    impl_->postgres_dsn = env_value("CHATROOM_POSTGRES_DSN");
    impl_->redis_host = env_value("CHATROOM_REDIS_HOST");
    impl_->redis_port = env_port("CHATROOM_REDIS_PORT", 6379);
    impl_->redis_password = env_value("CHATROOM_REDIS_PASSWORD");
    impl_->redis_db = env_port("CHATROOM_REDIS_DB", 0);
    impl_->status.postgres_configured = !impl_->postgres_dsn.empty();
    impl_->status.redis_configured = !impl_->redis_host.empty();
#ifndef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (impl_->status.postgres_configured) {
        impl_->status.postgres_error = "binary built without PostgreSQL support";
    }
    if (impl_->status.redis_configured) {
        impl_->status.redis_error = "binary built without Redis support";
    }
#endif
}

void ExternalServices::start() {
    if (impl_->running.exchange(true)) return;
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->status.postgres_configured && !impl_->ensure_postgres()) {
            std::cerr << "[PostgreSQL] initial connection failed; Outbox will retry\n";
        }
        if (impl_->status.redis_configured && !impl_->ensure_redis()) {
            std::cerr << "[Redis] initial connection failed; Outbox will retry\n";
        }
    }
    impl_->presence_thread = std::thread([this] {
        while (impl_->running.load()) {
            for (int i = 0; i < 20 && impl_->running.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
            if (!impl_->running.load()) break;
            std::lock_guard<std::mutex> lock(impl_->mutex);
            for (const auto& username : impl_->online_users) {
                if (!impl_->refresh_presence(username)) {
                    impl_->claim_presence(username);
                }
            }
        }
    });
#endif
}

void ExternalServices::stop() {
    if (!impl_->running.exchange(false)) return;
    if (impl_->presence_thread.joinable()) impl_->presence_thread.join();
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    for (const auto& username : impl_->online_users) {
        impl_->release_presence(username);
    }
    impl_->online_users.clear();
    impl_->close_postgres();
    impl_->close_redis();
#endif
}

bool ExternalServices::postgres_configured() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status.postgres_configured;
}

bool ExternalServices::redis_configured() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status.redis_configured;
}

bool ExternalServices::deliver_postgres(const json& envelope) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return false;
    const std::string event_id = envelope.value("event_id", "");
    const std::string origin = envelope.value("origin_node_id", "");
    const std::string event_type = envelope.value("type", "");
    const json data = envelope.value("data", json::object());
    const std::string payload = envelope.dump();
    const std::string created_at = std::to_string(envelope.value("ts", int64_t{0}));
    PGresult* begin = PQexec(impl_->postgres, "BEGIN;");
    const bool began = begin != nullptr && PQresultStatus(begin) == PGRES_COMMAND_OK;
    if (begin != nullptr) PQclear(begin);
    if (!began) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
        impl_->close_postgres();
        return false;
    }

    const char* values[]{event_id.c_str(), origin.c_str(), event_type.c_str(),
                         payload.c_str(), created_at.c_str()};
    constexpr const char* sql = R"(
        INSERT INTO chatroom_events
            (event_id, origin_node_id, event_type, payload, created_at)
        VALUES ($1, $2, $3, $4::jsonb, $5::bigint)
        ON CONFLICT (event_id) DO NOTHING;
    )";
    PGresult* result = PQexecParams(impl_->postgres, sql, 5, nullptr, values,
                                    nullptr, nullptr, 0);
    bool ok = result != nullptr && PQresultStatus(result) == PGRES_COMMAND_OK;
    if (result != nullptr) PQclear(result);

    const bool is_message = event_type == "chat" || event_type == "group_chat" ||
                            event_type == "dm" || event_type == "voice" ||
                            event_type == "image";
    const std::string msg_id = data.value("msg_id", "");
    if (ok && is_message && !msg_id.empty()) {
        const std::string from_user = data.value("from", "");
        const std::string to_user = data.value("to", "");
        const std::string group_name = data.value("group", "");
        const std::string channel = group_name.empty()
            ? (to_user.empty() ? "global" : "dm") : "group";
        const std::string data_payload = data.dump();
        const std::string message_ts = std::to_string(data.value("ts", int64_t{0}));
        const char* message_values[]{
            msg_id.c_str(), event_type.c_str(), from_user.c_str(),
            to_user.c_str(), group_name.c_str(), channel.c_str(),
            data_payload.c_str(), message_ts.c_str()
        };
        constexpr const char* message_sql = R"(
            INSERT INTO chatroom_messages
                (msg_id, message_type, from_user, to_user, group_name,
                 channel, payload, message_ts)
            VALUES ($1, $2, $3, NULLIF($4, ''), NULLIF($5, ''),
                    $6, $7::jsonb, $8::bigint)
            ON CONFLICT (msg_id) DO NOTHING;
        )";
        PGresult* message_result = PQexecParams(
            impl_->postgres, message_sql, 8, nullptr, message_values,
            nullptr, nullptr, 0);
        ok = message_result != nullptr &&
             PQresultStatus(message_result) == PGRES_COMMAND_OK;
        if (message_result != nullptr) PQclear(message_result);
    } else if (ok && event_type == "recall" && !msg_id.empty()) {
        const std::string data_payload = data.dump();
        const std::string from_user = data.value("from", "");
        const std::string to_user = data.value("to", "");
        const std::string group_name = data.value("group", "");
        const std::string channel = data.value(
            "channel", group_name.empty() ? (to_user.empty() ? "global" : "dm") : "group");
        const std::string message_ts = std::to_string(data.value("ts", int64_t{0}));
        const char* recall_values[]{
            msg_id.c_str(), from_user.c_str(), to_user.c_str(), group_name.c_str(),
            channel.c_str(), data_payload.c_str(), message_ts.c_str()
        };
        constexpr const char* recall_sql = R"(
            INSERT INTO chatroom_messages
                (msg_id, message_type, from_user, to_user, group_name,
                 channel, payload, message_ts, is_recalled)
            VALUES ($1, 'recall', $2, NULLIF($3, ''), NULLIF($4, ''),
                    $5, $6::jsonb, $7::bigint, TRUE)
            ON CONFLICT (msg_id) DO UPDATE
            SET is_recalled = TRUE,
                message_type = 'recall',
                payload = EXCLUDED.payload,
                updated_at = NOW();
        )";
        PGresult* recall_result = PQexecParams(
            impl_->postgres, recall_sql, 7, nullptr, recall_values,
            nullptr, nullptr, 0);
        ok = recall_result != nullptr &&
             PQresultStatus(recall_result) == PGRES_COMMAND_OK;
        if (recall_result != nullptr) PQclear(recall_result);
    }

    PGresult* finish = PQexec(impl_->postgres, ok ? "COMMIT;" : "ROLLBACK;");
    const bool finished = finish != nullptr && PQresultStatus(finish) == PGRES_COMMAND_OK;
    if (finish != nullptr) PQclear(finish);
    ok = ok && finished;
    if (!ok) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
        impl_->close_postgres();
    }
    return ok;
#else
    (void)envelope;
    return false;
#endif
}

ExternalAccountWriteResult ExternalServices::create_account(
    const UserAccount& account) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return ExternalAccountWriteResult::unavailable;
    const std::string created_at = std::to_string(account.created_at);
    const std::string last_login = std::to_string(account.last_login);
    const char* values[]{account.username.c_str(), account.password_hash.c_str(),
                         account.salt.c_str(), account.recovery_key.c_str(),
                         created_at.c_str(), last_login.c_str()};
    constexpr const char* sql = R"(
        INSERT INTO chatroom_accounts
            (username, password_hash, salt, recovery_key_hash, created_at, last_login)
        VALUES ($1, $2, $3, $4, $5::bigint, $6::bigint)
        ON CONFLICT (username) DO NOTHING
        RETURNING username;
    )";
    PGresult* result = PQexecParams(impl_->postgres, sql, 6, nullptr, values,
                                    nullptr, nullptr, 0);
    if (result == nullptr || PQresultStatus(result) != PGRES_TUPLES_OK) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
        if (result != nullptr) PQclear(result);
        impl_->close_postgres();
        return ExternalAccountWriteResult::unavailable;
    }
    const bool inserted = PQntuples(result) == 1;
    PQclear(result);
    return inserted ? ExternalAccountWriteResult::success
                    : ExternalAccountWriteResult::conflict;
#else
    (void)account;
    return ExternalAccountWriteResult::unavailable;
#endif
}

ExternalAccountLookup ExternalServices::load_account(const std::string& username) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return {};
    const char* values[]{username.c_str()};
    constexpr const char* sql = R"(
        SELECT username, password_hash, salt, recovery_key_hash,
               created_at, last_login
        FROM chatroom_accounts WHERE username = $1 AND is_deleted = FALSE;
    )";
    PGresult* result = PQexecParams(impl_->postgres, sql, 1, nullptr, values,
                                    nullptr, nullptr, 0);
    if (result == nullptr || PQresultStatus(result) != PGRES_TUPLES_OK) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
        if (result != nullptr) PQclear(result);
        impl_->close_postgres();
        return {};
    }
    if (PQntuples(result) == 0) {
        PQclear(result);
        return {ExternalAccountLookupStatus::not_found, {}};
    }
    UserAccount account;
    account.username = PQgetvalue(result, 0, 0);
    account.password_hash = PQgetvalue(result, 0, 1);
    account.salt = PQgetvalue(result, 0, 2);
    account.recovery_key = PQgetvalue(result, 0, 3);
    try {
        account.created_at = std::stoll(PQgetvalue(result, 0, 4));
        account.last_login = std::stoll(PQgetvalue(result, 0, 5));
    } catch (...) {
        PQclear(result);
        impl_->status.postgres_error = "invalid account timestamp";
        impl_->close_postgres();
        return {};
    }
    PQclear(result);
    return {ExternalAccountLookupStatus::found, std::move(account)};
#else
    (void)username;
    return {};
#endif
}

ExternalAccountsSnapshot ExternalServices::load_accounts() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return {};
    constexpr const char* sql = R"(
        SELECT username, password_hash, salt, recovery_key_hash,
               created_at, last_login
        FROM chatroom_accounts
        WHERE is_deleted = FALSE
        ORDER BY created_at ASC;
    )";
    PGresult* result = PQexec(impl_->postgres, sql);
    if (result == nullptr || PQresultStatus(result) != PGRES_TUPLES_OK) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
        if (result != nullptr) PQclear(result);
        impl_->close_postgres();
        return {};
    }
    ExternalAccountsSnapshot snapshot;
    snapshot.available = true;
    snapshot.accounts.reserve(static_cast<std::size_t>(PQntuples(result)));
    try {
        for (int row = 0; row < PQntuples(result); ++row) {
            UserAccount account;
            account.username = PQgetvalue(result, row, 0);
            account.password_hash = PQgetvalue(result, row, 1);
            account.salt = PQgetvalue(result, row, 2);
            account.recovery_key = PQgetvalue(result, row, 3);
            account.created_at = std::stoll(PQgetvalue(result, row, 4));
            account.last_login = std::stoll(PQgetvalue(result, row, 5));
            snapshot.accounts.push_back(std::move(account));
        }
    } catch (...) {
        snapshot = {};
        impl_->status.postgres_error = "invalid account timestamp";
    }
    PQclear(result);
    if (!snapshot.available) impl_->close_postgres();
    return snapshot;
#else
    return {};
#endif
}

ExternalAccountCount ExternalServices::account_count() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return {};
    PGresult* result = PQexec(
        impl_->postgres,
        "SELECT COUNT(*) FROM chatroom_accounts WHERE is_deleted = FALSE;");
    if (result == nullptr || PQresultStatus(result) != PGRES_TUPLES_OK ||
        PQntuples(result) != 1) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
        if (result != nullptr) PQclear(result);
        impl_->close_postgres();
        return {};
    }
    ExternalAccountCount count;
    try {
        count.count = static_cast<std::size_t>(std::stoull(PQgetvalue(result, 0, 0)));
        count.available = true;
    } catch (...) {
        impl_->status.postgres_error = "invalid account count";
    }
    PQclear(result);
    if (!count.available) impl_->close_postgres();
    return count;
#else
    return {};
#endif
}

bool ExternalServices::update_account(const UserAccount& account) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return false;
    const std::string created_at = std::to_string(account.created_at);
    const std::string last_login = std::to_string(account.last_login);
    const char* values[]{account.username.c_str(), account.password_hash.c_str(),
                         account.salt.c_str(), account.recovery_key.c_str(),
                         created_at.c_str(), last_login.c_str()};
    constexpr const char* sql = R"(
        UPDATE chatroom_accounts
        SET password_hash = $2, salt = $3, recovery_key_hash = $4,
            created_at = $5::bigint, last_login = $6::bigint,
            updated_at = NOW()
        WHERE username = $1 AND is_deleted = FALSE;
    )";
    PGresult* result = PQexecParams(impl_->postgres, sql, 6, nullptr, values,
                                    nullptr, nullptr, 0);
    const bool ok = result != nullptr &&
                    PQresultStatus(result) == PGRES_COMMAND_OK &&
                    std::string(PQcmdTuples(result)) == "1";
    if (!ok) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
    }
    if (result != nullptr) PQclear(result);
    if (!ok) impl_->close_postgres();
    return ok;
#else
    (void)account;
    return false;
#endif
}

bool ExternalServices::delete_account(const std::string& username) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_postgres()) return false;
    const char* values[]{username.c_str()};
    PGresult* result = PQexecParams(
        impl_->postgres,
        "UPDATE chatroom_accounts SET is_deleted = TRUE, updated_at = NOW() "
        "WHERE username = $1 AND is_deleted = FALSE;",
        1, nullptr, values, nullptr, nullptr, 0);
    const bool ok = result != nullptr && PQresultStatus(result) == PGRES_COMMAND_OK &&
                    std::string(PQcmdTuples(result)) == "1";
    if (!ok) {
        impl_->status.postgres_error = PQerrorMessage(impl_->postgres);
    }
    if (result != nullptr) PQclear(result);
    if (!ok) impl_->close_postgres();
    return ok;
#else
    (void)username;
    return false;
#endif
}

bool ExternalServices::deliver_redis(const json& envelope) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_redis()) return false;
    const std::string payload = envelope.dump();
    redisReply* stream_reply = static_cast<redisReply*>(redisCommand(
        impl_->redis, "XADD chatroom:events MAXLEN ~ 10000 * payload %b",
        payload.data(), payload.size()));
    const bool stream_ok = stream_reply != nullptr && stream_reply->type != REDIS_REPLY_ERROR;
    if (stream_reply != nullptr) freeReplyObject(stream_reply);
    redisReply* publish_reply = static_cast<redisReply*>(redisCommand(
        impl_->redis, "PUBLISH chatroom:events %b", payload.data(), payload.size()));
    const bool publish_ok = publish_reply != nullptr && publish_reply->type != REDIS_REPLY_ERROR;
    if (publish_reply != nullptr) freeReplyObject(publish_reply);
    if (!stream_ok || !publish_ok) impl_->close_redis();
    return stream_ok && publish_ok;
#else
    (void)envelope;
    return false;
#endif
}

bool ExternalServices::claim_presence(const std::string& username) {
    if (username.empty()) return false;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->status.redis_configured) return true;
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->claim_presence(username)) return false;
    impl_->online_users.insert(username);
    return true;
#else
    return false;
#endif
}

void ExternalServices::release_presence(const std::string& username) {
    if (username.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->status.redis_configured) return;
    impl_->online_users.erase(username);
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    impl_->release_presence(username);
#endif
}

bool ExternalServices::store_session(const std::string& token,
                                     const std::string& username,
                                     int ttl_seconds) {
    if (token.empty() || username.empty() || ttl_seconds <= 0) return false;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->status.redis_configured) return true;
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_redis()) return false;
    const std::string session_key = "chatroom:session:" + token;
    const std::string user_key = "chatroom:user_sessions:" + username;
    constexpr const char* script =
        "redis.call('SET', KEYS[1], ARGV[1], 'EX', ARGV[3]); "
        "redis.call('SADD', KEYS[2], ARGV[2]); "
        "redis.call('EXPIRE', KEYS[2], ARGV[3]); return 1";
    redisReply* reply = static_cast<redisReply*>(redisCommand(
        impl_->redis, "EVAL %s 2 %b %b %b %b %d", script,
        session_key.data(), session_key.size(), user_key.data(), user_key.size(),
        username.data(), username.size(), token.data(), token.size(), ttl_seconds));
    const bool ok = reply != nullptr && reply->type == REDIS_REPLY_INTEGER &&
                    reply->integer == 1;
    if (!ok) {
        impl_->status.redis_error = reply != nullptr && reply->str != nullptr
            ? reply->str : "Redis session write failed";
        impl_->close_redis();
    }
    if (reply != nullptr) freeReplyObject(reply);
    return ok;
#else
    return false;
#endif
}

std::string ExternalServices::verify_session(const std::string& token) {
    if (token.empty()) return {};
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->status.redis_configured) return {};
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_redis()) return {};
    const std::string key = "chatroom:session:" + token;
    redisReply* reply = static_cast<redisReply*>(redisCommand(
        impl_->redis, "GET %b", key.data(), key.size()));
    std::string username;
    if (reply != nullptr && reply->type == REDIS_REPLY_STRING &&
        reply->str != nullptr) {
        username.assign(reply->str, reply->len);
    } else if (reply == nullptr || reply->type == REDIS_REPLY_ERROR) {
        impl_->status.redis_error = reply != nullptr && reply->str != nullptr
            ? reply->str : "Redis session read failed";
        impl_->close_redis();
    }
    if (reply != nullptr) freeReplyObject(reply);
    return username;
#else
    return {};
#endif
}

bool ExternalServices::revoke_session(const std::string& token) {
    if (token.empty()) return true;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->status.redis_configured) return true;
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_redis()) return false;
    const std::string session_key = "chatroom:session:" + token;
    constexpr const char* script =
        "local username = redis.call('GET', KEYS[1]); "
        "if username then redis.call('DEL', KEYS[1]); "
        "redis.call('SREM', ARGV[1] .. username, ARGV[2]); return 1 end; "
        "return 0";
    const std::string user_prefix = "chatroom:user_sessions:";
    redisReply* reply = static_cast<redisReply*>(redisCommand(
        impl_->redis, "EVAL %s 1 %b %b %b", script,
        session_key.data(), session_key.size(),
        user_prefix.data(), user_prefix.size(), token.data(), token.size()));
    const bool ok = reply != nullptr && reply->type == REDIS_REPLY_INTEGER;
    if (!ok) {
        impl_->status.redis_error = reply != nullptr && reply->str != nullptr
            ? reply->str : "Redis session revoke failed";
        impl_->close_redis();
    }
    if (reply != nullptr) freeReplyObject(reply);
    return ok;
#else
    return false;
#endif
}

bool ExternalServices::revoke_user_sessions(const std::string& username) {
    if (username.empty()) return true;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->status.redis_configured) return true;
#ifdef CHATROOM_WITH_DISTRIBUTED_BACKENDS
    if (!impl_->ensure_redis()) return false;
    const std::string user_key = "chatroom:user_sessions:" + username;
    constexpr const char* script =
        "local tokens = redis.call('SMEMBERS', KEYS[1]); "
        "for _, token in ipairs(tokens) do redis.call('DEL', ARGV[1] .. token) end; "
        "redis.call('DEL', KEYS[1]); return #tokens";
    const std::string session_prefix = "chatroom:session:";
    redisReply* reply = static_cast<redisReply*>(redisCommand(
        impl_->redis, "EVAL %s 1 %b %b", script,
        user_key.data(), user_key.size(),
        session_prefix.data(), session_prefix.size()));
    const bool ok = reply != nullptr && reply->type == REDIS_REPLY_INTEGER;
    if (!ok) {
        impl_->status.redis_error = reply != nullptr && reply->str != nullptr
            ? reply->str : "Redis user session revoke failed";
        impl_->close_redis();
    }
    if (reply != nullptr) freeReplyObject(reply);
    return ok;
#else
    return false;
#endif
}

ExternalServiceStatus ExternalServices::status() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status;
}

} // namespace chat
