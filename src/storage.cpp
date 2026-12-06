#include "chat/storage.hpp"
#include <sqlite3.h>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <memory>
#include <stdexcept>

namespace chat {

namespace {

json group_rows(sqlite3* db, const char* sql,
                std::initializer_list<std::string_view> parameters = {}) {
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &raw, nullptr) != SQLITE_OK) {
        throw std::runtime_error("group query failed");
    }
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    int index = 0;
    for (const auto value : parameters) {
        if (sqlite3_bind_text(raw, ++index, value.empty() ? "" : value.data(),
                              static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) {
            throw std::runtime_error("group parameter failed");
        }
    }
    json rows = json::array();
    int result;
    while ((result = sqlite3_step(raw)) == SQLITE_ROW) {
        json row = json::object();
        for (int col = 0; col < sqlite3_column_count(raw); ++col) {
            const char* field = sqlite3_column_name(raw, col);
            const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(raw, col));
            row[field] = value ? json(std::string(value, sqlite3_column_bytes(raw, col))) : json(nullptr);
        }
        rows.push_back(std::move(row));
    }
    if (result != SQLITE_DONE) throw std::runtime_error("group operation failed");
    return rows;
}

constexpr auto group_role_query =
    "SELECT 'owner' AS role FROM chat_groups WHERE name=?1 AND owner=?2 "
    "UNION ALL SELECT role FROM chat_group_members WHERE group_name=?1 AND username=?2;";

} // namespace

json StorageManager::contact_command(const std::string& actor, const std::string& action,
                                     const std::string& value, const std::string& reason) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    const auto error = [](const char* message) { return json{{"error", message}}; };
    if (!db_) return error("联系人数据库不可用");
    bool transaction = false;
    try {
        if (action == "add" || action == "remove" || action == "approve" || action == "reject") {
            if (value.empty() || value == actor) return error("请选择其他已注册账号");
            group_rows(db_, "BEGIN IMMEDIATE;");
            transaction = true;
            if (action == "add") {
                if (group_rows(db_, "SELECT username FROM users WHERE username=?;", {value}).empty()) {
                    group_rows(db_, "ROLLBACK;");
                    return error("该账号不存在");
                }
                const auto existing = group_rows(db_, R"(
                    SELECT 1 FROM user_contacts WHERE owner=?1 AND contact=?2
                    UNION ALL SELECT 1 FROM contact_requests WHERE sender=?2 AND recipient=?1;
                )", {actor, value});
                if (!existing.empty()) {
                    group_rows(db_, "ROLLBACK;");
                    return error("你们已是好友，或对方已向你发送申请");
                }
                group_rows(db_, "INSERT OR IGNORE INTO contact_requests(sender,recipient,reason) VALUES(?,?,?);",
                           {actor, value, reason});
            } else if (action == "remove") {
                group_rows(db_, "DELETE FROM user_contacts WHERE (owner=?1 AND contact=?2) OR (owner=?2 AND contact=?1);",
                           {actor, value});
            } else {
                if (group_rows(db_, "SELECT 1 FROM contact_requests WHERE sender=? AND recipient=?;",
                               {value, actor}).empty()) {
                    group_rows(db_, "ROLLBACK;");
                    return error("申请不存在或已处理");
                }
                if (action == "approve") {
                    group_rows(db_, "INSERT OR IGNORE INTO user_contacts VALUES(?1,?2),(?2,?1);", {actor, value});
                }
                group_rows(db_, "DELETE FROM contact_requests WHERE sender=? AND recipient=?;", {value, actor});
            }
            group_rows(db_, "COMMIT;");
            transaction = false;
        }
        if (action != "suggest") {
            if (action != "list" && action != "add" && action != "remove" &&
                action != "approve" && action != "reject") return error("未知联系人操作");
            return {{"contacts", group_rows(db_,
                "SELECT contact AS username FROM user_contacts WHERE owner=? ORDER BY contact;", {actor})},
                {"incoming", group_rows(db_,
                    "SELECT sender AS username, reason FROM contact_requests WHERE recipient=? ORDER BY sender;", {actor})},
                {"outgoing", group_rows(db_,
                    "SELECT recipient AS username FROM contact_requests WHERE sender=? ORDER BY recipient;", {actor})}};
        }
        if (action != "suggest") return error("未知联系人操作");
        const bool users_only = value.starts_with('@');
        const bool groups_only = value.starts_with('#');
        const std::string_view prefix = std::string_view(value).substr(users_only || groups_only ? 1 : 0);
        if (prefix.empty()) return {{"users", json::array()}, {"groups", json::array()}};
        auto users = groups_only ? json::array() : group_rows(db_, R"(
            SELECT u.username, CASE WHEN c.contact IS NOT NULL THEN 'friend'
                WHEN incoming.sender IS NOT NULL THEN 'incoming'
                WHEN outgoing.recipient IS NOT NULL THEN 'outgoing' ELSE 'none' END AS relation
            FROM users u LEFT JOIN user_contacts c ON c.owner=?1 AND c.contact=u.username
            LEFT JOIN contact_requests incoming ON incoming.sender=u.username AND incoming.recipient=?1
            LEFT JOIN contact_requests outgoing ON outgoing.sender=?1 AND outgoing.recipient=u.username
            WHERE u.username<>?1 AND substr(u.username,1,length(?2))=?2 COLLATE NOCASE
            ORDER BY u.username COLLATE NOCASE LIMIT 8;
        )", {actor, prefix});
        auto groups = users_only ? json::array() : group_rows(db_, R"(
            SELECT g.name, CASE WHEN g.owner=?1 THEN 'owner' ELSE COALESCE(m.role, '') END AS role,
                   COALESCE(r.status,'') AS status,
                   CASE WHEN g.owner IS NULL THEN 'yes' ELSE 'no' END AS legacy
            FROM chat_groups g
            LEFT JOIN chat_group_members m ON m.group_name=g.name AND m.username=?1
            LEFT JOIN chat_group_requests r ON r.group_name=g.name AND r.username=?1
            WHERE substr(g.name,1,length(?2))=?2 COLLATE NOCASE
            ORDER BY g.name COLLATE NOCASE LIMIT 8;
        )", {actor, prefix});
        return {{"users", std::move(users)}, {"groups", std::move(groups)}};
    } catch (const std::exception&) {
        if (transaction) sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return error("联系人操作暂时无法完成，请重试");
    }
}

bool StorageManager::is_group_member(const std::string& group, const std::string& username) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    try {
        return db_ && !group_rows(db_, group_role_query, {group, username}).empty();
    } catch (const std::exception&) {
        return false;
    }
}

void StorageManager::recover_legacy_groups() {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (db_) execute_sql(R"(
        INSERT OR IGNORE INTO chat_groups(name, owner, created_at)
        SELECT group_name, NULL, MIN(timestamp) FROM messages
        WHERE group_name IS NOT NULL AND group_name <> '' GROUP BY group_name;
    )");
}

std::optional<std::string> StorageManager::message_group(const std::string& message_id) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    try {
        if (!db_) return std::nullopt;
        const auto rows = group_rows(db_,
            "SELECT COALESCE(group_name, '') AS name FROM messages WHERE msg_id=?;", {message_id});
        if (rows.empty()) return std::nullopt;
        return rows.front().at("name").get<std::string>();
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::vector<std::string> StorageManager::group_members(const std::string& group) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<std::string> members;
    if (!db_) return members;
    try {
        const auto rows = group_rows(db_,
            "SELECT owner AS username FROM chat_groups WHERE name=?1 AND owner IS NOT NULL "
            "UNION SELECT username FROM chat_group_members WHERE group_name=?1;", {group});
        for (const auto& row : rows) members.push_back(row.at("username").get<std::string>());
    } catch (const std::exception&) {
        members.clear();
    }
    return members;
}

json StorageManager::group_command(const std::string& actor, const std::string& action,
                                   const std::string& group, const std::string& target,
                                   const std::string& reason) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    const auto error = [](const char* message) { return json{{"error", message}}; };
    if (!db_) return error("群组数据库不可用");
    bool transaction = false;
    try {
        if (action == "legacy") {
            return {{"groups", group_rows(db_,
                "SELECT name FROM chat_groups WHERE owner IS NULL ORDER BY name;")}};
        }
        if (action == "list") {
            return {{"groups", group_rows(db_,
                "SELECT name, 'owner' AS role FROM chat_groups WHERE owner=?1 "
                "UNION ALL SELECT group_name AS name, role FROM chat_group_members WHERE username=?1 ORDER BY name;",
                {actor})},
                {"requests", group_rows(db_,
                    "SELECT group_name AS name, status FROM chat_group_requests WHERE username=? "
                    "AND status <> 'approved' ORDER BY requested_at DESC;", {actor})}};
        }
        if (action != "details") {
            group_rows(db_, "BEGIN IMMEDIATE;");
            transaction = true;
        }
        const auto perform = [&]() -> json {
            const auto existing = group_rows(db_, "SELECT owner FROM chat_groups WHERE name=?;", {group});
            if (action == "create") {
                if (!existing.empty()) return error("该群已存在，请提交入群申请");
                group_rows(db_, "INSERT INTO chat_groups VALUES(?, ?, ?);",
                           {group, actor, std::to_string(now_ms())});
                return {{"role", "owner"}};
            }
            if (existing.empty()) return error("未找到该群，请核对群名");
            if (action == "recover") {
                if (!existing.front()["owner"].is_null()) return error("该群已有群主");
                group_rows(db_, "UPDATE chat_groups SET owner=? WHERE name=?;", {target, group});
                group_rows(db_, "DELETE FROM chat_group_requests WHERE group_name=? AND username=?;", {group, target});
                return {{"owner", target}};
            }
            const auto roles = group_rows(db_, group_role_query, {group, actor});
            const auto role = roles.empty() ? std::string{} : roles.front().at("role").get<std::string>();
            if (action == "apply") {
                if (!role.empty()) return {{"role", role}};
                if (reason.empty()) return error("请填写入群申请理由");
                group_rows(db_,
                    "INSERT INTO chat_group_requests(group_name, username, requested_at, status, reason) "
                    "VALUES(?, ?, ?, 'pending', ?) "
                    "ON CONFLICT(group_name, username) DO UPDATE SET status='pending', "
                    "requested_at=excluded.requested_at, reason=excluded.reason "
                    "WHERE status <> 'pending';", {group, actor, std::to_string(now_ms()), reason});
                return {{"status", "pending"}, {"awaiting_owner", existing.front()["owner"].is_null()},
                        {"moderators", group_rows(db_,
                            "SELECT owner AS username FROM chat_groups WHERE name=?1 AND owner IS NOT NULL "
                            "UNION SELECT username FROM chat_group_members WHERE group_name=?1 AND role='admin';",
                            {group})}};
            }
            if (role.empty()) return error("请先加入该群");
            const bool moderator = role == "owner" || role == "admin";
            if (action == "details") {
                auto members = group_rows(db_,
                    "SELECT owner AS username, 'owner' AS role FROM chat_groups WHERE name=?1 AND owner IS NOT NULL "
                    "UNION ALL SELECT username, role FROM chat_group_members WHERE group_name=?1;", {group});
                auto requests = moderator ? group_rows(db_,
                    "SELECT username, reason FROM chat_group_requests WHERE group_name=? AND status='pending' "
                    "ORDER BY requested_at;", {group}) : json::array();
                return {{"role", role}, {"members", std::move(members)}, {"pending", std::move(requests)}};
            }
            if (action == "approve" || action == "reject") {
                if (!moderator) return error("只有群主和管理员可以审批");
                const auto pending = group_rows(db_,
                    "SELECT status FROM chat_group_requests WHERE group_name=? AND username=? AND status='pending';",
                    {group, target});
                if (pending.empty()) return error("该申请已处理或不存在");
                if (action == "approve") {
                    group_rows(db_, "INSERT OR IGNORE INTO chat_group_members VALUES(?, ?, 'member');",
                               {group, target});
                }
                group_rows(db_, "UPDATE chat_group_requests SET status=? WHERE group_name=? AND username=?;",
                           {action == "approve" ? "approved" : "rejected", group, target});
                return {{"ok", true}};
            }
            if (action == "promote" || action == "demote") {
                if (role != "owner") return error("只有群主可以设置管理员");
                if (group_rows(db_, "SELECT role FROM chat_group_members WHERE group_name=? AND username=?;",
                               {group, target}).empty()) return error("请选择群内成员");
                group_rows(db_, "UPDATE chat_group_members SET role=? WHERE group_name=? AND username=?;",
                           {action == "promote" ? "admin" : "member", group, target});
                return {{"ok", true}};
            }
            return error("未知的群组操作");
        };
        auto response = perform();
        if (transaction) group_rows(db_, response.contains("error") ? "ROLLBACK;" : "COMMIT;");
        return response;
    } catch (const std::exception&) {
        if (transaction) sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        return error("群组操作暂时无法完成，请重试");
    }
}

StorageManager::StorageManager(const std::string& db_path)
    : db_path_(db_path), db_(nullptr) {
}

StorageManager::~StorageManager() {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

StorageManager::StorageManager(StorageManager&& other) noexcept {
    std::scoped_lock lock(db_mutex_, other.db_mutex_);
    db_path_ = std::move(other.db_path_);
    db_ = other.db_;
    duplicate_messages_.store(other.duplicate_messages_.load());
    other.db_ = nullptr;
    other.duplicate_messages_.store(0);
}

StorageManager& StorageManager::operator=(StorageManager&& other) noexcept {
    if (this != &other) {
        std::scoped_lock lock(db_mutex_, other.db_mutex_);
        if (db_) {
            sqlite3_close_v2(db_);
        }
        db_path_ = std::move(other.db_path_);
        db_ = other.db_;
        duplicate_messages_.store(other.duplicate_messages_.load());
        other.db_ = nullptr;
        other.duplicate_messages_.store(0);
    }
    return *this;
}

bool StorageManager::execute_sql(const std::string& sql) {
    char* err_msg = nullptr;
    const int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err_msg);
    if (rc != SQLITE_OK) {
        std::cerr << "[Storage] SQL error: " << (err_msg ? err_msg : "unknown") << " | Query: " << sql << '\n';
        sqlite3_free(err_msg);
        return false;
    }
    return true;
}

bool StorageManager::column_exists(const std::string& table, const std::string& column) const {
    if (!db_) return false;
    const std::string sql = "PRAGMA table_info(" + table + ");";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    bool found = false;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        if (name && column == name) {
            found = true;
            break;
        }
    }
    sqlite3_finalize(stmt);
    return found;
}

bool StorageManager::record_migration(int version, const std::string& name) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql = R"(
        INSERT OR IGNORE INTO schema_migrations(version, name, applied_at)
        VALUES (?, ?, ?);
    )";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(stmt, 1, version);
    sqlite3_bind_text(stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, now_ms());
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

bool StorageManager::create_tables_and_indexes() {
    const std::string sql = R"(
        CREATE TABLE IF NOT EXISTS schema_migrations (
            version INTEGER PRIMARY KEY,
            name TEXT NOT NULL,
            applied_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS users (
            username TEXT PRIMARY KEY,
            password_hash TEXT NOT NULL,
            salt TEXT NOT NULL,
            created_at INTEGER NOT NULL,
            last_login INTEGER NOT NULL,
            recovery_key TEXT DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS messages (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            msg_id TEXT,
            msg_type TEXT NOT NULL,
            from_user TEXT NOT NULL,
            to_user TEXT,
            group_name TEXT,
            channel TEXT NOT NULL,
            text TEXT,
            voice_url TEXT,
            duration INTEGER DEFAULT 0,
            image_url TEXT,
            raw_json TEXT NOT NULL,
            timestamp INTEGER NOT NULL,
            is_read INTEGER DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS message_dedup (
            msg_id TEXT PRIMARY KEY,
            first_seen_at INTEGER NOT NULL
        );

        CREATE TABLE IF NOT EXISTS cluster_outbox (
            event_id TEXT NOT NULL,
            peer_url TEXT NOT NULL,
            payload_json TEXT NOT NULL,
            attempt_count INTEGER NOT NULL DEFAULT 0,
            next_attempt_at INTEGER NOT NULL,
            created_at INTEGER NOT NULL,
            PRIMARY KEY(event_id, peer_url)
        );

        CREATE INDEX IF NOT EXISTS idx_msg_ts ON messages(timestamp);
        CREATE INDEX IF NOT EXISTS idx_msg_channel_ts ON messages(channel, timestamp);
        CREATE INDEX IF NOT EXISTS idx_msg_group ON messages(group_name, timestamp);
        CREATE INDEX IF NOT EXISTS idx_msg_dm ON messages(from_user, to_user, timestamp);
        CREATE INDEX IF NOT EXISTS idx_msg_unread ON messages(to_user, is_read);
        CREATE INDEX IF NOT EXISTS idx_cluster_outbox_due
            ON cluster_outbox(next_attempt_at, created_at);
    )";
    if (!execute_sql(sql)) return false;

    // v1: 老数据库的 users 表早于恢复码功能，需要按列存在性安全升级。
    if (!column_exists("users", "recovery_key")) {
        if (!execute_sql("ALTER TABLE users ADD COLUMN recovery_key TEXT DEFAULT '';")) {
            return false;
        }
    }
    if (!record_migration(1, "baseline_schema")) return false;
    if (!record_migration(2, "users_recovery_key")) return false;
    // v3: 不删除旧消息，只把既有 ID 回填到去重表。之后重复投递会被原子拦截。
    if (!execute_sql(R"(
        INSERT OR IGNORE INTO message_dedup(msg_id, first_seen_at)
        SELECT msg_id, MIN(timestamp) FROM messages
        WHERE msg_id IS NOT NULL AND msg_id != '' GROUP BY msg_id;
    )")) return false;
    if (!record_migration(3, "message_idempotency")) return false;
    if (!record_migration(4, "durable_cluster_outbox")) return false;
    if (!execute_sql(R"(
        CREATE TABLE IF NOT EXISTS chat_groups (
            name TEXT PRIMARY KEY, owner TEXT, created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS chat_group_members (
            group_name TEXT NOT NULL REFERENCES chat_groups(name), username TEXT NOT NULL,
            role TEXT NOT NULL CHECK(role IN ('admin','member')),
            PRIMARY KEY(group_name, username)
        );
        CREATE TABLE IF NOT EXISTS chat_group_requests (
            group_name TEXT NOT NULL REFERENCES chat_groups(name), username TEXT NOT NULL,
            requested_at INTEGER NOT NULL, status TEXT NOT NULL CHECK(status IN ('pending','approved','rejected')),
            PRIMARY KEY(group_name, username)
        );
        CREATE INDEX IF NOT EXISTS idx_chat_group_members_user ON chat_group_members(username);
        CREATE INDEX IF NOT EXISTS idx_chat_group_requests_user ON chat_group_requests(username);
        CREATE TRIGGER IF NOT EXISTS chat_group_account_deleted AFTER DELETE ON users BEGIN
            UPDATE chat_groups SET owner=NULL WHERE owner=OLD.username;
            DELETE FROM chat_group_members WHERE username=OLD.username;
            DELETE FROM chat_group_requests WHERE username=OLD.username;
        END;
    )")) return false;
    if (!record_migration(5, "persistent_chat_groups")) return false;
    if (!execute_sql(R"(
        CREATE TABLE IF NOT EXISTS user_contacts (
            owner TEXT NOT NULL REFERENCES users(username) ON DELETE CASCADE,
            contact TEXT NOT NULL REFERENCES users(username) ON DELETE CASCADE,
            PRIMARY KEY(owner, contact), CHECK(owner <> contact)
        );
        CREATE INDEX IF NOT EXISTS idx_user_contacts_contact ON user_contacts(contact);
    )")) return false;
    if (!record_migration(6, "personal_contacts")) return false;
    if (!execute_sql("BEGIN IMMEDIATE;")) return false;
    const bool requests_ready =
        (column_exists("chat_group_requests", "reason") ||
         execute_sql("ALTER TABLE chat_group_requests ADD COLUMN reason TEXT NOT NULL DEFAULT '';")) &&
        execute_sql(R"(
            CREATE TABLE IF NOT EXISTS contact_requests (
                sender TEXT NOT NULL REFERENCES users(username) ON DELETE CASCADE,
                recipient TEXT NOT NULL REFERENCES users(username) ON DELETE CASCADE,
                reason TEXT NOT NULL,
                PRIMARY KEY(sender, recipient), CHECK(sender <> recipient)
            );
            CREATE INDEX IF NOT EXISTS idx_contact_requests_recipient ON contact_requests(recipient);
            INSERT OR IGNORE INTO contact_requests(sender,recipient,reason)
            SELECT c.owner,c.contact,'' FROM user_contacts c
            WHERE NOT EXISTS(SELECT 1 FROM schema_migrations WHERE version=7)
              AND NOT EXISTS(SELECT 1 FROM user_contacts other WHERE other.owner=c.contact AND other.contact=c.owner);
            DELETE FROM user_contacts AS c
            WHERE NOT EXISTS(SELECT 1 FROM schema_migrations WHERE version=7)
              AND NOT EXISTS(SELECT 1 FROM user_contacts other WHERE other.owner=c.contact AND other.contact=c.owner);
        )") && record_migration(7, "request_approval_and_reasons");
    if (!requests_ready || !execute_sql("COMMIT;")) {
        execute_sql("ROLLBACK;");
        return false;
    }
    return execute_sql(R"(
        CREATE TABLE IF NOT EXISTS user_mutes (
            nickname TEXT PRIMARY KEY,
            muted_until INTEGER NOT NULL
        );
    )") && record_migration(8, "persistent_user_mutes");
}

bool StorageManager::set_mute(const std::string& nickname, int64_t until) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    const char* sql = until > 0
        ? "INSERT INTO user_mutes(nickname, muted_until) VALUES(?, ?) "
          "ON CONFLICT(nickname) DO UPDATE SET muted_until=excluded.muted_until"
        : "DELETE FROM user_mutes WHERE nickname=?";
    sqlite3_stmt* raw = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, sql, -1, &raw, nullptr) != SQLITE_OK) return false;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    sqlite3_bind_text(stmt.get(), 1, nickname.c_str(), -1, SQLITE_TRANSIENT);
    if (until > 0) sqlite3_bind_int64(stmt.get(), 2, until);
    return sqlite3_step(stmt.get()) == SQLITE_DONE;
}

std::optional<int64_t> StorageManager::muted_until(const std::string& nickname) const {
    std::lock_guard<std::mutex> lock(db_mutex_);
    sqlite3_stmt* raw = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_,
            "SELECT muted_until FROM user_mutes WHERE nickname=?", -1, &raw, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    sqlite3_bind_text(stmt.get(), 1, nickname.c_str(), -1, SQLITE_TRANSIENT);
    const int result = sqlite3_step(stmt.get());
    if (result == SQLITE_ROW) return sqlite3_column_int64(stmt.get(), 0);
    if (result == SQLITE_DONE) return 0;
    return std::nullopt;
}

bool StorageManager::init() {
    std::lock_guard<std::mutex> lock(db_mutex_);

    // 确保父目录存在
    const auto parent_dir = std::filesystem::path(db_path_).parent_path();
    if (!parent_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent_dir, ec);
    }

    const int rc = sqlite3_open(db_path_.c_str(), &db_);
    if (rc != SQLITE_OK) {
        std::cerr << "[Storage] Cannot open database: " << (db_ ? sqlite3_errmsg(db_) : "alloc failure") << '\n';
        if (db_) {
            sqlite3_close_v2(db_);
            db_ = nullptr;
        }
        return false;
    }

    // 启用 WAL 模式与并发性能优化
    sqlite3_busy_timeout(db_, 3000);
    execute_sql("PRAGMA journal_mode = WAL;");
    execute_sql("PRAGMA synchronous = NORMAL;");
    execute_sql("PRAGMA foreign_keys = ON;");

    return create_tables_and_indexes();
}

int StorageManager::schema_version() const {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    int version = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(MAX(version), 0) FROM schema_migrations;",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) version = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
    }
    return version;
}

// ========== 用户管理 ==========

bool StorageManager::save_user(const UserAccount& user) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return false;

    const char* sql = R"(
        INSERT INTO users (username, password_hash, salt, created_at, last_login, recovery_key)
        VALUES (?, ?, ?, ?, ?, ?)
        ON CONFLICT(username) DO UPDATE SET
            password_hash = excluded.password_hash,
            salt = excluded.salt,
            created_at = excluded.created_at,
            last_login = excluded.last_login,
            recovery_key = CASE WHEN excluded.recovery_key != '' THEN excluded.recovery_key ELSE users.recovery_key END;
    )";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    sqlite3_bind_text(stmt, 1, user.username.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, user.password_hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, user.salt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, user.created_at);
    sqlite3_bind_int64(stmt, 5, user.last_login);
    sqlite3_bind_text(stmt, 6, user.recovery_key.c_str(), -1, SQLITE_TRANSIENT);

    const int step_res = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return step_res == SQLITE_DONE;
}

bool StorageManager::delete_user(const std::string& username) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM users WHERE username = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(stmt, 1, username.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

std::optional<UserAccount> StorageManager::get_user(const std::string& username) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return std::nullopt;

    const char* sql = "SELECT username, password_hash, salt, created_at, last_login, recovery_key FROM users WHERE username = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }

    sqlite3_bind_text(stmt, 1, username.c_str(), -1, SQLITE_TRANSIENT);

    std::optional<UserAccount> acc;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        UserAccount u;
        u.username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        u.password_hash = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        u.salt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        u.created_at = sqlite3_column_int64(stmt, 3);
        u.last_login = sqlite3_column_int64(stmt, 4);
        const char* rk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        u.recovery_key = rk ? rk : "";
        acc = std::move(u);
    }

    sqlite3_finalize(stmt);
    return acc;
}

std::vector<UserAccount> StorageManager::get_all_users() {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<UserAccount> result;
    if (!db_) return result;

    const char* sql = "SELECT username, password_hash, salt, created_at, last_login, recovery_key FROM users ORDER BY created_at ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return result;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        UserAccount u;
        u.username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        u.password_hash = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        u.salt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        u.created_at = sqlite3_column_int64(stmt, 3);
        u.last_login = sqlite3_column_int64(stmt, 4);
        const char* rk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        u.recovery_key = rk ? rk : "";
        result.push_back(std::move(u));
    }

    sqlite3_finalize(stmt);
    return result;
}

std::size_t StorageManager::user_count() {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return 0;

    const char* sql = "SELECT COUNT(*) FROM users;";
    sqlite3_stmt* stmt = nullptr;
    std::size_t count = 0;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = static_cast<std::size_t>(sqlite3_column_int64(stmt, 0));
        }
        sqlite3_finalize(stmt);
    }
    return count;
}

bool StorageManager::update_last_login(const std::string& username, int64_t ts) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return false;

    const char* sql = "UPDATE users SET last_login = ? WHERE username = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    sqlite3_bind_int64(stmt, 1, ts);
    sqlite3_bind_text(stmt, 2, username.c_str(), -1, SQLITE_TRANSIENT);

    const int step_res = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return step_res == SQLITE_DONE;
}

// ========== 消息持久化与检索 ==========

bool StorageManager::save_message(const json& msg, int is_read) {
    return save_message_with_outbox(msg, is_read, {});
}

bool StorageManager::save_message_with_outbox(
    const json& msg, int is_read,
    const std::vector<ClusterOutboxRecord>& outbox_records,
    bool* inserted_out) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (inserted_out) *inserted_out = false;
    if (!db_) return false;

    const std::string msg_id = msg.value("msg_id", "");
    const std::string msg_type = msg.value("type", "chat");
    const std::string from_user = msg.value("from", "");
    const std::string to_user = msg.value("to", "");
    const std::string group_name = msg.value("group", "");
    
    std::string channel = "global";
    if (!group_name.empty()) {
        channel = "group";
    } else if (msg_type == "dm" || !to_user.empty()) {
        channel = "dm";
    }

    const std::string text = msg.value("text", "");
    const std::string voice_url = msg.value("voice_url", "");
    const int duration = msg.value("duration", 0);
    const std::string image_url = msg.value("image_url", "");
    const std::string raw_json = msg.dump();
    const int64_t ts = msg.value("ts", now_ms());

    if (!execute_sql("BEGIN IMMEDIATE;")) return false;
    if (!msg_id.empty()) {
        sqlite3_stmt* dedup_stmt = nullptr;
        const char* dedup_sql = "INSERT OR IGNORE INTO message_dedup(msg_id, first_seen_at) VALUES (?, ?);";
        if (sqlite3_prepare_v2(db_, dedup_sql, -1, &dedup_stmt, nullptr) != SQLITE_OK) {
            execute_sql("ROLLBACK;");
            return false;
        }
        sqlite3_bind_text(dedup_stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(dedup_stmt, 2, ts);
        const bool dedup_ok = sqlite3_step(dedup_stmt) == SQLITE_DONE;
        const bool duplicate = dedup_ok && sqlite3_changes(db_) == 0;
        sqlite3_finalize(dedup_stmt);
        if (!dedup_ok) {
            execute_sql("ROLLBACK;");
            return false;
        }
        if (duplicate) {
            execute_sql("COMMIT;");
            duplicate_messages_.fetch_add(1);
            return true;
        }
    }

    const char* sql = R"(
        INSERT INTO messages (msg_id, msg_type, from_user, to_user, group_name, channel, text, voice_url, duration, image_url, raw_json, timestamp, is_read)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        execute_sql("ROLLBACK;");
        return false;
    }

    sqlite3_bind_text(stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, msg_type.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, from_user.c_str(), -1, SQLITE_TRANSIENT);
    if (!to_user.empty()) sqlite3_bind_text(stmt, 4, to_user.c_str(), -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(stmt, 4);

    if (!group_name.empty()) sqlite3_bind_text(stmt, 5, group_name.c_str(), -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(stmt, 5);

    sqlite3_bind_text(stmt, 6, channel.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, text.c_str(), -1, SQLITE_TRANSIENT);
    if (!voice_url.empty()) sqlite3_bind_text(stmt, 8, voice_url.c_str(), -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(stmt, 8);

    sqlite3_bind_int(stmt, 9, duration);
    if (!image_url.empty()) sqlite3_bind_text(stmt, 10, image_url.c_str(), -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(stmt, 10);

    sqlite3_bind_text(stmt, 11, raw_json.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 12, ts);
    sqlite3_bind_int(stmt, 13, is_read);

    const int step_res = sqlite3_step(stmt);
    const bool ok = (step_res == SQLITE_DONE);
    int64_t inserted_id = 0;
    if (ok) {
        inserted_id = sqlite3_last_insert_rowid(db_);
    }
    sqlite3_finalize(stmt);

    if (ok) {
        const char* outbox_sql = R"(
            INSERT OR IGNORE INTO cluster_outbox
                (event_id, peer_url, payload_json, attempt_count, next_attempt_at, created_at)
            VALUES (?, ?, ?, ?, ?, ?);
        )";
        for (const auto& record : outbox_records) {
            sqlite3_stmt* outbox_stmt = nullptr;
            if (sqlite3_prepare_v2(db_, outbox_sql, -1, &outbox_stmt, nullptr) != SQLITE_OK) {
                execute_sql("ROLLBACK;");
                return false;
            }
            sqlite3_bind_text(outbox_stmt, 1, record.event_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(outbox_stmt, 2, record.peer_url.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(outbox_stmt, 3, record.payload_json.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(outbox_stmt, 4, static_cast<int>(record.attempt_count));
            sqlite3_bind_int64(outbox_stmt, 5, record.next_attempt_at);
            sqlite3_bind_int64(outbox_stmt, 6, record.created_at);
            const bool outbox_ok = sqlite3_step(outbox_stmt) == SQLITE_DONE;
            sqlite3_finalize(outbox_stmt);
            if (!outbox_ok) {
                execute_sql("ROLLBACK;");
                return false;
            }
        }
        if (!execute_sql("COMMIT;")) return false;
        if (inserted_out) *inserted_out = true;
    } else {
        execute_sql("ROLLBACK;");
    }

    if (ok) {
        std::string dest = group_name.empty() ? (to_user.empty() ? "Global" : ("@" + to_user)) : ("#" + group_name);
        std::cout << "[DB:INSERT] #" << inserted_id << " [" << channel << "] " << from_user << " -> " << dest
                  << ": \"" << (text.empty() ? ("[" + msg_type + "]") : text) << "\"" << '\n';
    }
    return ok;
}

std::vector<json> StorageManager::get_recent_messages(std::size_t limit,
                                                      const std::string& channel,
                                                      const std::string& group) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<json> list;
    if (!db_ || limit == 0) return list;

    std::string sql;
    if (!group.empty()) {
        sql = "SELECT raw_json FROM messages WHERE group_name = ? ORDER BY timestamp DESC, id DESC LIMIT ?;";
    } else if (channel == "global") {
        sql = "SELECT raw_json FROM messages WHERE channel = 'global' ORDER BY timestamp DESC, id DESC LIMIT ?;";
    } else {
        sql = "SELECT raw_json FROM messages ORDER BY timestamp DESC, id DESC LIMIT ?;";
    }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return list;
    }

    if (!group.empty()) {
        sqlite3_bind_text(stmt, 1, group.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(limit));
    } else {
        sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* raw = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (raw) {
            try {
                list.push_back(json::parse(raw));
            } catch (...) {}
        }
    }

    sqlite3_finalize(stmt);
    // 反转为时间递增顺序，便于前端直接顺序展示
    std::reverse(list.begin(), list.end());
    return list;
}

std::optional<json> StorageManager::agent_history(const std::string& requester, const std::string& group) {
    std::lock_guard lock(db_mutex_);
    if (!db_ || requester.empty()) return std::nullopt;
    if (!group.empty() && group_rows(db_, group_role_query, {group, requester}).empty()) {
        return std::nullopt;
    }
    // Return only live text in the authorized conversation, with no attachments or credentials.
    constexpr auto sql = R"(
        SELECT from_user, substr(text, 1, 500), timestamp FROM (
            SELECT from_user, text, timestamp, id FROM messages
            WHERE channel = ?1 AND (?2 = '' OR group_name = ?2) AND msg_type = ?3
              AND text <> '' AND text <> '[消息已撤回]'
              AND COALESCE(json_extract(raw_json, '$.agent'), 0) = 0
            ORDER BY timestamp DESC, id DESC LIMIT 31
        ) ORDER BY timestamp, id;
    )";
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &raw, nullptr) != SQLITE_OK) return std::nullopt;
    const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    sqlite3_bind_text(raw, 1, group.empty() ? "global" : "group", -1, SQLITE_STATIC);
    sqlite3_bind_text(raw, 2, group.data(), static_cast<int>(group.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(raw, 3, group.empty() ? "chat" : "group_chat", -1, SQLITE_STATIC);
    json rows = json::array();
    int result;
    while ((result = sqlite3_step(raw)) == SQLITE_ROW) {
        const auto field = [raw](int col) {
            const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(raw, col));
            return value ? std::string(value, sqlite3_column_bytes(raw, col)) : std::string{};
        };
        rows.push_back({{"from", field(0)}, {"text", field(1)}, {"ts", sqlite3_column_int64(raw, 2)}});
    }
    if (result != SQLITE_DONE) return std::nullopt;
    return rows;
}

std::vector<json> StorageManager::dm_history(const std::string& user, const std::string& peer,
                                             std::size_t limit) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<json> messages;
    sqlite3_stmt* raw = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, R"(
        SELECT raw_json FROM messages
        WHERE channel = 'dm' AND
              ((from_user = ?1 AND to_user = ?2) OR (from_user = ?2 AND to_user = ?1))
        ORDER BY timestamp DESC, id DESC LIMIT ?3
    )", -1, &raw, nullptr) != SQLITE_OK) return messages;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    sqlite3_bind_text(stmt.get(), 1, user.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.get(), 2, peer.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt.get(), 3, static_cast<sqlite3_int64>(limit));
    while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
        const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), 0));
        if (!data) continue;
        auto message = json::parse(data, nullptr, false);
        if (message.is_object()) messages.push_back(std::move(message));
    }
    return messages;
}

std::size_t StorageManager::message_count() {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return 0;

    const char* sql = "SELECT COUNT(*) FROM messages;";
    sqlite3_stmt* stmt = nullptr;
    std::size_t count = 0;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = static_cast<std::size_t>(sqlite3_column_int64(stmt, 0));
        }
        sqlite3_finalize(stmt);
    }
    return count;
}

uint64_t StorageManager::duplicate_message_count() const {
    return duplicate_messages_.load();
}

bool StorageManager::enqueue_cluster_outbox(const ClusterOutboxRecord& record) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_ || record.event_id.empty() || record.peer_url.empty() || record.payload_json.empty()) {
        return false;
    }
    const char* sql = R"(
        INSERT OR IGNORE INTO cluster_outbox
            (event_id, peer_url, payload_json, attempt_count, next_attempt_at, created_at)
        VALUES (?, ?, ?, ?, ?, ?);
    )";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, record.event_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, record.peer_url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, record.payload_json.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 4, static_cast<int>(record.attempt_count));
    sqlite3_bind_int64(stmt, 5, record.next_attempt_at);
    sqlite3_bind_int64(stmt, 6, record.created_at);
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<StorageManager::ClusterOutboxRecord>
StorageManager::load_cluster_outbox(std::size_t limit) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<ClusterOutboxRecord> records;
    if (!db_ || limit == 0) return records;
    const char* sql = R"(
        SELECT event_id, peer_url, payload_json, attempt_count, next_attempt_at, created_at
        FROM cluster_outbox
        ORDER BY next_attempt_at, created_at
        LIMIT ?;
    )";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return records;
    sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ClusterOutboxRecord record;
        const auto text = [stmt](int column) {
            const auto* value = sqlite3_column_text(stmt, column);
            return value ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
        };
        record.event_id = text(0);
        record.peer_url = text(1);
        record.payload_json = text(2);
        record.attempt_count = static_cast<unsigned int>(sqlite3_column_int(stmt, 3));
        record.next_attempt_at = sqlite3_column_int64(stmt, 4);
        record.created_at = sqlite3_column_int64(stmt, 5);
        records.push_back(std::move(record));
    }
    sqlite3_finalize(stmt);
    return records;
}

bool StorageManager::reschedule_cluster_outbox(const std::string& event_id,
                                               const std::string& peer_url,
                                               unsigned int attempt_count,
                                               int64_t next_attempt_at) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = R"(
        UPDATE cluster_outbox SET attempt_count = ?, next_attempt_at = ?
        WHERE event_id = ? AND peer_url = ?;
    )";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(stmt, 1, static_cast<int>(attempt_count));
    sqlite3_bind_int64(stmt, 2, next_attempt_at);
    sqlite3_bind_text(stmt, 3, event_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, peer_url.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) == 1;
    sqlite3_finalize(stmt);
    return ok;
}

bool StorageManager::complete_cluster_outbox(const std::string& event_id,
                                             const std::string& peer_url) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "DELETE FROM cluster_outbox WHERE event_id = ? AND peer_url = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, event_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, peer_url.c_str(), -1, SQLITE_TRANSIENT);
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

std::size_t StorageManager::cluster_outbox_count() const {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    std::size_t count = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM cluster_outbox;", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = static_cast<std::size_t>(sqlite3_column_int64(stmt, 0));
        }
        sqlite3_finalize(stmt);
    }
    return count;
}

std::vector<json> StorageManager::search_messages(const std::string& query,
                                                  const std::string& channel,
                                                  const std::string& group,
                                                  std::size_t limit) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<json> list;
    if (!db_ || query.empty() || limit == 0) return list;

    std::string sql;
    const std::string pattern = "%" + query + "%";

    if (!group.empty()) {
        sql = "SELECT raw_json FROM messages WHERE group_name = ? AND text LIKE ? ORDER BY timestamp DESC LIMIT ?;";
    } else if (channel == "global") {
        sql = "SELECT raw_json FROM messages WHERE channel = 'global' AND text LIKE ? ORDER BY timestamp DESC LIMIT ?;";
    } else {
        sql = "SELECT raw_json FROM messages WHERE text LIKE ? ORDER BY timestamp DESC LIMIT ?;";
    }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return list;
    }

    if (!group.empty()) {
        sqlite3_bind_text(stmt, 1, group.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, pattern.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 3, static_cast<sqlite3_int64>(limit));
    } else if (channel == "global") {
        sqlite3_bind_text(stmt, 1, pattern.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(limit));
    } else {
        sqlite3_bind_text(stmt, 1, pattern.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(limit));
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* raw = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (raw) {
            try {
                list.push_back(json::parse(raw));
            } catch (...) {}
        }
    }
    sqlite3_finalize(stmt);
    return list;
}

bool StorageManager::recall_message(const std::string& msg_id,
                                    const std::string& operator_name,
                                    bool is_admin,
                                    std::string& err_msg,
                                    json& recalled_msg_out) {
    return recall_message_with_outbox(msg_id, operator_name, is_admin, "", "", {},
                                      now_ms(), err_msg, recalled_msg_out);
}

bool StorageManager::recall_message_with_outbox(
    const std::string& msg_id, const std::string& operator_name, bool is_admin,
    const std::string& event_id, const std::string& origin_node_id,
    const std::vector<std::string>& peer_urls, int64_t event_created_at,
    std::string& err_msg, json& recalled_msg_out) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_ || msg_id.empty()) {
        err_msg = "无效的消息 ID";
        return false;
    }
    if (!peer_urls.empty() && (event_id.empty() || origin_node_id.empty())) {
        err_msg = "无效的集群撤回事件";
        return false;
    }
    if (!execute_sql("BEGIN IMMEDIATE;")) {
        err_msg = "启动撤回事务失败";
        return false;
    }

    const char* select_sql = "SELECT from_user, to_user, group_name, channel, text, timestamp, raw_json FROM messages WHERE msg_id = ? LIMIT 1;";
    sqlite3_stmt* select_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, select_sql, -1, &select_stmt, nullptr) != SQLITE_OK) {
        execute_sql("ROLLBACK;");
        err_msg = "数据库查询失败";
        return false;
    }
    sqlite3_bind_text(select_stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);

    if (sqlite3_step(select_stmt) != SQLITE_ROW) {
        sqlite3_finalize(select_stmt);
        execute_sql("ROLLBACK;");
        err_msg = "消息不存在或已被清理";
        return false;
    }

    const char* from_ptr = reinterpret_cast<const char*>(sqlite3_column_text(select_stmt, 0));
    const char* to_ptr = reinterpret_cast<const char*>(sqlite3_column_text(select_stmt, 1));
    const char* group_ptr = reinterpret_cast<const char*>(sqlite3_column_text(select_stmt, 2));
    const char* channel_ptr = reinterpret_cast<const char*>(sqlite3_column_text(select_stmt, 3));
    const char* text_ptr = reinterpret_cast<const char*>(sqlite3_column_text(select_stmt, 4));
    const int64_t ts = sqlite3_column_int64(select_stmt, 5);

    const std::string from_user = from_ptr ? from_ptr : "";
    const std::string to_user = to_ptr ? to_ptr : "";
    const std::string group_name = group_ptr ? group_ptr : "";
    const std::string channel = channel_ptr ? channel_ptr : "global";
    const std::string text = text_ptr ? text_ptr : "";

    sqlite3_finalize(select_stmt);

    if (text == "[消息已撤回]") {
        execute_sql("ROLLBACK;");
        err_msg = "该消息已被撤回";
        return false;
    }

    const int64_t now = now_ms();
    constexpr int64_t kRecallWindowMs = 120 * 1000; // 2 分钟 (120 秒)
    if (!is_admin && (now - ts > kRecallWindowMs)) {
        execute_sql("ROLLBACK;");
        err_msg = "发送已超过 2 分钟，无法撤回";
        return false;
    }

    if (!is_admin && from_user != operator_name) {
        execute_sql("ROLLBACK;");
        err_msg = "只能撤回自己发送的消息";
        return false;
    }

    json updated_payload{
        {"type", "recall"},
        {"msg_id", msg_id},
        {"operator", operator_name},
        {"from", from_user},
        {"channel", channel},
        {"ts", now}
    };
    if (!to_user.empty()) updated_payload["to"] = to_user;
    if (!group_name.empty()) updated_payload["group"] = group_name;

    const std::string updated_raw = updated_payload.dump();

    const char* update_sql = "UPDATE messages SET text = '[消息已撤回]', raw_json = ? WHERE msg_id = ?;";
    sqlite3_stmt* update_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, update_sql, -1, &update_stmt, nullptr) != SQLITE_OK) {
        execute_sql("ROLLBACK;");
        err_msg = "更新撤回状态失败";
        return false;
    }
    sqlite3_bind_text(update_stmt, 1, updated_raw.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(update_stmt, 2, msg_id.c_str(), -1, SQLITE_TRANSIENT);

    const int update_res = sqlite3_step(update_stmt);
    sqlite3_finalize(update_stmt);

    if (update_res != SQLITE_DONE) {
        execute_sql("ROLLBACK;");
        err_msg = "撤回保存失败";
        return false;
    }

    if (!peer_urls.empty()) {
        const json envelope{
            {"event_id", event_id},
            {"origin_node_id", origin_node_id},
            {"type", "recall"},
            {"data", updated_payload},
            {"ts", event_created_at}
        };
        const std::string payload_json = envelope.dump();
        const char* outbox_sql = R"(
            INSERT INTO cluster_outbox
                (event_id, peer_url, payload_json, attempt_count, next_attempt_at, created_at)
            VALUES (?, ?, ?, 0, ?, ?);
        )";
        for (const auto& peer_url : peer_urls) {
            sqlite3_stmt* outbox_stmt = nullptr;
            if (sqlite3_prepare_v2(db_, outbox_sql, -1, &outbox_stmt, nullptr) != SQLITE_OK) {
                execute_sql("ROLLBACK;");
                err_msg = "创建撤回 Outbox 失败";
                return false;
            }
            sqlite3_bind_text(outbox_stmt, 1, event_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(outbox_stmt, 2, peer_url.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(outbox_stmt, 3, payload_json.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(outbox_stmt, 4, event_created_at);
            sqlite3_bind_int64(outbox_stmt, 5, event_created_at);
            const bool outbox_ok = sqlite3_step(outbox_stmt) == SQLITE_DONE;
            sqlite3_finalize(outbox_stmt);
            if (!outbox_ok) {
                execute_sql("ROLLBACK;");
                err_msg = "写入撤回 Outbox 失败";
                return false;
            }
        }
    }
    if (!execute_sql("COMMIT;")) {
        execute_sql("ROLLBACK;");
        err_msg = "提交撤回事务失败";
        return false;
    }

    std::cout << "[DB:RECALL] msg_id=" << msg_id << " by " << operator_name << " in [" << channel << "]\n";
    recalled_msg_out = std::move(updated_payload);
    return true;
}

// ========== 私聊与未读消息管理 ==========

std::map<std::string, int> StorageManager::get_unread_counts(const std::string& to_user) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::map<std::string, int> counts;
    if (!db_ || to_user.empty()) return counts;

    const char* sql = "SELECT from_user, COUNT(*) FROM messages WHERE to_user = ? AND is_read = 0 GROUP BY from_user;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return counts;
    }

    sqlite3_bind_text(stmt, 1, to_user.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* sender = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const int cnt = sqlite3_column_int(stmt, 1);
        if (sender) {
            counts[sender] = cnt;
        }
    }
    sqlite3_finalize(stmt);
    return counts;
}

std::vector<json> StorageManager::get_unread_dms(const std::string& to_user) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<json> dms;
    if (!db_ || to_user.empty()) return dms;

    const char* sql = "SELECT raw_json FROM messages WHERE to_user = ? AND is_read = 0 ORDER BY timestamp ASC, id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return dms;
    }

    sqlite3_bind_text(stmt, 1, to_user.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* raw = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (raw) {
            try {
                dms.push_back(json::parse(raw));
            } catch (...) {}
        }
    }
    sqlite3_finalize(stmt);
    return dms;
}

bool StorageManager::mark_dms_read(const std::string& to_user, const std::string& from_user) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    if (!db_ || to_user.empty()) return false;

    sqlite3_stmt* stmt = nullptr;
    if (from_user.empty()) {
        const char* sql = "UPDATE messages SET is_read = 1 WHERE to_user = ? AND is_read = 0;";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, to_user.c_str(), -1, SQLITE_TRANSIENT);
    } else {
        const char* sql = "UPDATE messages SET is_read = 1 WHERE to_user = ? AND from_user = ? AND is_read = 0;";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, to_user.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, from_user.c_str(), -1, SQLITE_TRANSIENT);
    }

    const int step_res = sqlite3_step(stmt);
    const int affected = sqlite3_changes(db_);
    sqlite3_finalize(stmt);
    if (step_res == SQLITE_DONE && affected > 0) {
        std::cout << "[DB:READ] " << to_user << " marked " << affected << " DMs from " << (from_user.empty() ? "all" : from_user) << " as read\n";
    }
    return step_res == SQLITE_DONE;
}

std::vector<StorageManager::DbMessageRecord> StorageManager::get_db_messages(int64_t since_id, std::size_t limit) {
    std::lock_guard<std::mutex> lock(db_mutex_);
    std::vector<DbMessageRecord> list;
    if (!db_ || limit == 0) return list;

    std::string sql;
    if (since_id > 0) {
        sql = "SELECT id, msg_id, msg_type, from_user, to_user, group_name, channel, text, voice_url, duration, image_url, timestamp, is_read "
              "FROM messages WHERE id > ? ORDER BY id ASC LIMIT ?;";
    } else {
        sql = "SELECT id, msg_id, msg_type, from_user, to_user, group_name, channel, text, voice_url, duration, image_url, timestamp, is_read "
              "FROM messages ORDER BY id DESC LIMIT ?;";
    }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return list;
    }

    if (since_id > 0) {
        sqlite3_bind_int64(stmt, 1, since_id);
        sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(limit));
    } else {
        sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        DbMessageRecord rec;
        rec.id = sqlite3_column_int64(stmt, 0);
        const char* c_msg_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* c_msg_type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        const char* c_from = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        const char* c_to = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        const char* c_group = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        const char* c_channel = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        const char* c_text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        const char* c_voice = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        rec.duration = sqlite3_column_int(stmt, 9);
        const char* c_image = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        rec.timestamp = sqlite3_column_int64(stmt, 11);
        rec.is_read = sqlite3_column_int(stmt, 12);

        if (c_msg_id) rec.msg_id = c_msg_id;
        if (c_msg_type) rec.msg_type = c_msg_type;
        if (c_from) rec.from_user = c_from;
        if (c_to) rec.to_user = c_to;
        if (c_group) rec.group_name = c_group;
        if (c_channel) rec.channel = c_channel;
        if (c_text) rec.text = c_text;
        if (c_voice) rec.voice_url = c_voice;
        if (c_image) rec.image_url = c_image;
        rec.is_recalled = (rec.text == "[消息已撤回]");

        list.push_back(std::move(rec));
    }

    sqlite3_finalize(stmt);
    if (since_id <= 0) {
        std::reverse(list.begin(), list.end());
    }
    return list;
}

// ========== 历史数据平滑迁移 ==========

void StorageManager::migrate_from_json_files(const std::string& users_json_path,
                                             const std::string& messages_jsonl_path) {
    // 1. 迁移 users.json
    if (user_count() == 0 && std::filesystem::exists(users_json_path)) {
        try {
            std::ifstream file(users_json_path);
            if (file) {
                json j;
                file >> j;
                if (j.is_array()) {
                    for (const auto& item : j) {
                        UserAccount acc = UserAccount::from_json(item);
                        if (!acc.username.empty()) {
                            save_user(acc);
                        }
                    }
                    std::cout << "[Storage] Migrated " << j.size() << " users from " << users_json_path << " into SQLite.\n";
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "[Storage] Warning: failed migrating users from " << users_json_path << ": " << e.what() << '\n';
        }
    }

    // 2. 迁移 messages.jsonl
    if (message_count() == 0 && std::filesystem::exists(messages_jsonl_path)) {
        try {
            std::ifstream file(messages_jsonl_path);
            std::string line;
            std::size_t migrated_count = 0;
            execute_sql("BEGIN TRANSACTION;");
            while (std::getline(file, line)) {
                if (line.empty()) continue;
                try {
                    json msg = json::parse(line);
                    // 历史消息默认标为已读 is_read = 1
                    save_message(msg, 1);
                    ++migrated_count;
                } catch (...) {}
            }
            execute_sql("COMMIT;");
            if (migrated_count > 0) {
                std::cout << "[Storage] Migrated " << migrated_count << " messages from " << messages_jsonl_path << " into SQLite.\n";
            }
        } catch (const std::exception& e) {
            execute_sql("ROLLBACK;");
            std::cerr << "[Storage] Warning: failed migrating messages from " << messages_jsonl_path << ": " << e.what() << '\n';
        }
    }
}

} // namespace chat
