#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>

#include "chat/types.hpp"

namespace chat {

struct ExternalServiceStatus {
    bool postgres_configured{false};
    bool postgres_ready{false};
    bool redis_configured{false};
    bool redis_ready{false};
    std::string postgres_error;
    std::string redis_error;
};

enum class ExternalAccountWriteResult {
    success,
    conflict,
    unavailable
};

enum class ExternalAccountLookupStatus {
    found,
    not_found,
    unavailable
};

struct ExternalAccountLookup {
    ExternalAccountLookupStatus status{ExternalAccountLookupStatus::unavailable};
    UserAccount account;
};

struct ExternalAccountsSnapshot {
    bool available{false};
    std::vector<UserAccount> accounts;
};

struct ExternalAccountCount {
    bool available{false};
    std::size_t count{0};
};

// Optional production integrations. The default desktop build keeps these
// disabled; the container build enables libpq + hiredis.
class ExternalServices {
public:
    ExternalServices();
    ~ExternalServices();
    ExternalServices(const ExternalServices&) = delete;
    ExternalServices& operator=(const ExternalServices&) = delete;

    void configure_from_environment(const std::string& node_id);
    void start();
    void stop();

    bool postgres_configured() const;
    bool redis_configured() const;
    bool deliver_postgres(const json& envelope);
    bool deliver_redis(const json& envelope);
    // PostgreSQL 账号主数据；只持久化密码/恢复码摘要，不存储明文凭证。
    ExternalAccountWriteResult create_account(const UserAccount& account);
    ExternalAccountLookup load_account(const std::string& username);
    ExternalAccountsSnapshot load_accounts();
    ExternalAccountCount account_count();
    bool update_account(const UserAccount& account);
    bool delete_account(const std::string& username);
    // Redis 原子租约：未配置 Redis 时退化为本地模式并返回 true。
    bool claim_presence(const std::string& username);
    void release_presence(const std::string& username);
    // Redis 共享会话：配置 Redis 后，Token 可在任意聊天室节点校验。
    bool store_session(const std::string& token, const std::string& username,
                       int ttl_seconds);
    std::string verify_session(const std::string& token);
    bool revoke_session(const std::string& token);
    bool revoke_user_sessions(const std::string& username);
    ExternalServiceStatus status() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace chat
