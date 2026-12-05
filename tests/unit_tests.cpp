// Chatroom 单元测试
// 覆盖 UserManager 与 WsHandler 的核心逻辑。
// 需要链接: src/user_manager.cpp src/ws_handler.cpp
#include "chat/user_manager.hpp"
#include "chat/ws_handler.hpp"
#include "chat/storage.hpp"
#include "chat/rate_limiter.hpp"
#include "chat/cluster_manager.hpp"
#include <sqlite3.h>

#include <cassert>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

using namespace chat;

static int g_failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("  [FAIL] %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                               \
        } else {                                                        \
            std::printf("  [ok]   %s\n", #cond);                        \
        }                                                               \
    } while (0)

static void test_user_manager() {
    std::printf("== UserManager ==\n");
    UserManager um;

    // 空昵称 / 非空昵称登录
    CHECK(!um.user_online("", "127.0.0.1:1"));
    CHECK(um.user_online("Alice", "127.0.0.1:10001"));
    CHECK(um.online_count() == 1);
    CHECK(um.is_online("Alice"));

    // 昵称重复
    CHECK(!um.user_online("Alice", "127.0.0.1:10002"));
    CHECK(um.online_count() == 1);

    // 第二个用户
    CHECK(um.user_online("Bob", "127.0.0.1:10003"));
    CHECK(um.online_count() == 2);

    // online_users 列表
    auto users = um.online_users();
    CHECK(users.size() == 2);
    bool has_alice = false, has_bob = false;
    for (const auto& u : users) {
        if (u.nickname == "Alice") has_alice = true;
        if (u.nickname == "Bob") has_bob = true;
    }
    CHECK(has_alice && has_bob);

    // 下线
    CHECK(um.user_offline("Bob"));
    CHECK(um.online_count() == 1);
    CHECK(!um.is_online("Bob"));
    CHECK(!um.user_offline("Nobody"));

    // 日志（格式化输出）
    OnlineUser u{"Carol", "127.0.0.1:9999", 1690000000000LL};
    um.log_online(u);
    um.log_offline("Carol", 1234567);  // => 1234s
}

static void test_ws_handler_basics() {
    std::printf("== WsHandler（注册/计数/移除，无真实连接）==\n");
    WsHandler h;

    CHECK(h.connection_count() == 0);
    // 注册一个空的 void*（不真实发送，仅测映射逻辑）
    h.register_ws("Alice", reinterpret_cast<void*>(0x1));
    h.register_ws("Bob", reinterpret_cast<void*>(0x2));
    CHECK(h.connection_count() == 2);
    h.unregister_ws("Alice");
    CHECK(h.connection_count() == 1);
    h.unregister_ws("Nobody");  // 不影响
    CHECK(h.connection_count() == 1);
}

static void test_ws_handler_sink() {
    std::printf("== WsHandler（sink 消息流）==\n");
    WsHandler h;
    std::vector<ChatMessage> received;
    h.set_message_sink([&](const ChatMessage& m) { received.push_back(m); });

    // 没有真实连接，broadcast 不会崩溃；sink 应当被调用。
    h.handle_text("Alice", "hello");
    CHECK(received.size() == 1);
    if (received.size() == 1) {
        CHECK(received[0].from == "Alice");
        CHECK(received[0].text == "hello");
        CHECK(received[0].ts > 0);
    }

    // 再次调用 sink 依旧生效
    h.handle_text("Bob", "hi there");
    CHECK(received.size() == 2);
}

static void test_user_accounts_and_tokens() {
    std::printf("== UserManager 账号与Token测试 ==\n");
    std::string test_accounts_file = "build/test_users.json";
    std::error_code ec;
    std::filesystem::remove(test_accounts_file, ec);
    UserManager um(test_accounts_file);

    std::string err;
    // 注册账号
    std::string recovery_key;
    CHECK(um.register_account("DevUser", "secret123", err, &recovery_key));
    CHECK(um.account_count() == 1);
    CHECK(um.has_account("DevUser"));
    CHECK(recovery_key.rfind("REC-", 0) == 0);
    CHECK(um.get_recovery_key("DevUser").empty());
    const auto accounts = um.all_accounts();
    CHECK(accounts.size() == 1);
    if (accounts.size() == 1) {
        CHECK(accounts[0].password_hash.rfind("pbkdf2_sha256$", 0) == 0);
        CHECK(accounts[0].recovery_key.rfind("sha256$", 0) == 0);
        CHECK(accounts[0].recovery_key.find(recovery_key) == std::string::npos);
    }

    // 重复注册拒绝
    CHECK(!um.register_account("DevUser", "otherpass", err));

    // 密码认证成功
    CHECK(um.authenticate_account("DevUser", "secret123", err));

    // 密码错误拒绝
    CHECK(!um.authenticate_account("DevUser", "wrongpass", err));

    // 恢复码可以容忍大小写和横线差异，但错误值必须拒绝。
    CHECK(!um.verify_and_reset_password("DevUser", "REC-WRONG-KEY", "newsecret456", err));
    std::string flexible_key = recovery_key;
    flexible_key.erase(std::remove(flexible_key.begin(), flexible_key.end(), '-'), flexible_key.end());
    std::transform(flexible_key.begin(), flexible_key.end(), flexible_key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    CHECK(um.verify_and_reset_password("DevUser", flexible_key, "newsecret456", err));
    CHECK(!um.authenticate_account("DevUser", "secret123", err));
    CHECK(um.authenticate_account("DevUser", "newsecret456", err));

    // Token 签发与校验
    std::string token = um.issue_token("DevUser");
    CHECK(!token.empty());
    CHECK(um.verify_token(token) == "DevUser");

    // 无效 Token 校验
    CHECK(um.verify_token("invalid_token_xyz").empty());

    // 注销 Token
    um.revoke_token(token);
    CHECK(um.verify_token(token).empty());
}

static void test_rate_limiter() {
    std::printf("== RateLimiter 限流与防爆破测试 ==\n");
    RateLimiter rl(1000, 5, 5);

    // 连续发送 5 条消息正常通过
    for (int i = 0; i < 5; ++i) {
        CHECK(rl.allow_message("userA"));
    }
    // 第 6 条消息触发限流
    CHECK(!rl.allow_message("userA"));
    // 另一个用户不受影响
    CHECK(rl.allow_message("userB"));

    // 登录防爆破测试
    const std::string ip = "192.168.1.100";
    CHECK(rl.allow_login_attempt(ip));
    for (int i = 0; i < 4; ++i) {
        rl.record_login_failure(ip, 5, 300);
    }
    CHECK(rl.allow_login_attempt(ip));
    // 第 5 次失败，触发锁定
    rl.record_login_failure(ip, 5, 300);
    CHECK(!rl.allow_login_attempt(ip));
    CHECK(rl.get_login_locked_remaining_seconds(ip) > 0);

    // 成功登录后重置
    rl.reset_login_failure(ip);
    CHECK(rl.allow_login_attempt(ip));
    CHECK(rl.get_login_locked_remaining_seconds(ip) == 0);
}

static void test_storage_search_and_recall() {
    std::printf("== StorageManager 搜索与撤回测试 ==\n");
    std::string db_file = "build/test_storage.db";
    std::error_code ec;
    std::filesystem::remove(db_file, ec);
    StorageManager sm(db_file);
    CHECK(sm.init());
    CHECK(sm.schema_version() == 8);
    UserAccount disposable{
        .username = "DeleteMe",
        .password_hash = "hash",
        .salt = "salt",
        .created_at = now_ms(),
        .last_login = now_ms(),
        .recovery_key = "sha256$hash"
    };
    CHECK(sm.save_user(disposable));
    CHECK(sm.get_user("DeleteMe").has_value());
    CHECK(sm.delete_user("DeleteMe"));
    CHECK(!sm.get_user("DeleteMe").has_value());

    json m1{{"type", "chat"}, {"from", "Alice"}, {"text", "Hello world and Antigravity"}, {"ts", now_ms()}, {"msg_id", "m_1"}};
    json m2{{"type", "chat"}, {"from", "Bob"}, {"text", "Hi Alice from C++20"}, {"ts", now_ms()}, {"msg_id", "m_2"}};
    sm.save_message(m1, 1);
    sm.save_message(m2, 1);
    CHECK(sm.message_count() == 2);
    CHECK(sm.save_message(m1, 1));
    CHECK(sm.message_count() == 2);
    CHECK(sm.duplicate_message_count() == 1);

    StorageManager::ClusterOutboxRecord outbox{
        "event_1", "http://127.0.0.1:9999",
        json{{"event_id", "event_1"}, {"type", "chat"}}.dump(),
        0, now_ms(), now_ms()};
    CHECK(sm.enqueue_cluster_outbox(outbox));
    CHECK(sm.cluster_outbox_count() == 1);
    auto pending = sm.load_cluster_outbox();
    CHECK(pending.size() == 1);
    CHECK(pending[0].event_id == "event_1");
    CHECK(sm.reschedule_cluster_outbox("event_1", "http://127.0.0.1:9999", 2, now_ms() + 500));
    pending = sm.load_cluster_outbox();
    CHECK(pending.size() == 1 && pending[0].attempt_count == 2);
    CHECK(sm.complete_cluster_outbox("event_1", "http://127.0.0.1:9999"));
    CHECK(sm.cluster_outbox_count() == 0);

    json m3{{"type", "chat"}, {"from", "Carol"}, {"text", "atomic outbox"},
            {"ts", now_ms()}, {"msg_id", "m_atomic"}};
    const int64_t outbox_now = now_ms();
    std::vector<StorageManager::ClusterOutboxRecord> atomic_records{
        {"event_atomic", "http://127.0.0.1:9001", "{\"event_id\":\"event_atomic\"}", 0, outbox_now, outbox_now},
        {"event_atomic", "http://127.0.0.1:9002", "{\"event_id\":\"event_atomic\"}", 0, outbox_now, outbox_now},
    };
    bool inserted = false;
    CHECK(sm.save_message_with_outbox(m3, 1, atomic_records, &inserted));
    CHECK(inserted);
    CHECK(sm.message_count() == 3);
    CHECK(sm.cluster_outbox_count() == 2);
    std::vector<StorageManager::ClusterOutboxRecord> duplicate_records{
        {"should_not_exist", "http://127.0.0.1:9003", "{}", 0, outbox_now, outbox_now}};
    CHECK(sm.save_message_with_outbox(m3, 1, duplicate_records, &inserted));
    CHECK(!inserted);
    CHECK(sm.message_count() == 3);
    CHECK(sm.cluster_outbox_count() == 2);
    CHECK(sm.complete_cluster_outbox("event_atomic", "http://127.0.0.1:9001"));
    CHECK(sm.complete_cluster_outbox("event_atomic", "http://127.0.0.1:9002"));
    CHECK(sm.cluster_outbox_count() == 0);

    // 全文搜索测试
    auto r1 = sm.search_messages("Antigravity");
    CHECK(r1.size() == 1);
    if (!r1.empty()) {
        CHECK(r1[0]["from"] == "Alice");
    }

    auto r2 = sm.search_messages("nonexistent");
    CHECK(r2.empty());

    // 消息撤回测试
    std::string err;
    json recalled;
    // 非本人非管理员撤回被拒绝
    CHECK(!sm.recall_message("m_1", "Bob", false, err, recalled));
    // 本人撤回与两个 Outbox 记录在同一事务中提交。
    const int64_t recall_now = now_ms();
    CHECK(sm.recall_message_with_outbox(
        "m_1", "Alice", false, "event_recall", "unit_node",
        {"http://127.0.0.1:9001", "http://127.0.0.1:9002"}, recall_now,
        err, recalled));
    CHECK(recalled["msg_id"] == "m_1");
    CHECK(sm.cluster_outbox_count() == 2);
    pending = sm.load_cluster_outbox();
    CHECK(pending.size() == 2);
    if (!pending.empty()) {
        const auto envelope = json::parse(pending[0].payload_json);
        CHECK(envelope["type"] == "recall");
        CHECK(envelope["data"]["msg_id"] == "m_1");
    }
    CHECK(sm.complete_cluster_outbox("event_recall", "http://127.0.0.1:9001"));
    CHECK(sm.complete_cluster_outbox("event_recall", "http://127.0.0.1:9002"));
    // 已撤回消息不能再次撤回
    CHECK(!sm.recall_message("m_1", "Alice", false, err, recalled));
    // 搜索时已撤回消息不应出现
    auto r3 = sm.search_messages("Antigravity");
    CHECK(r3.empty());

    // A voice attachment in a DM must survive a read acknowledgement without becoming public.
    const auto public_count = sm.get_recent_messages(100, "global").size();
    const json private_voice{{"type", "voice"}, {"from", "Alice"}, {"to", "Bob"},
                             {"url", "/api/voice/123"}, {"ts", now_ms()}, {"msg_id", "voice_dm"}};
    CHECK(sm.save_message(private_voice, 0));
    CHECK(sm.get_recent_messages(100, "global").size() == public_count);
    CHECK(sm.get_unread_dms("Bob").size() == 1);
    CHECK(sm.dm_history("Alice", "Bob", 50).size() == 1);
    CHECK(sm.dm_history("Carol", "Alice", 50).empty());
    CHECK(sm.mark_dms_read("Bob", "Alice"));
    CHECK(sm.get_unread_dms("Bob").empty());
    CHECK(sm.dm_history("Bob", "Alice", 50).size() == 1);

    // 模拟 Outbox 写入阶段故障：业务消息必须随事务一起回滚。
    const std::size_t before_rollback = sm.message_count();
    sqlite3* raw_db = nullptr;
    CHECK(sqlite3_open(db_file.c_str(), &raw_db) == SQLITE_OK);
    CHECK(sqlite3_exec(raw_db, "DROP TABLE cluster_outbox;", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw_db);
    // Outbox 写入失败时，撤回状态必须回滚。
    CHECK(!sm.recall_message_with_outbox(
        "m_2", "Bob", false, "event_recall_rollback", "unit_node",
        {"http://127.0.0.1:9001"}, now_ms(), err, recalled));
    CHECK(sm.search_messages("Hi Alice").size() == 1);
    json rollback_message{{"type", "chat"}, {"from", "Rollback"},
                          {"text", "must not persist"}, {"ts", now_ms()},
                          {"msg_id", "m_rollback"}};
    bool rollback_inserted = false;
    CHECK(!sm.save_message_with_outbox(rollback_message, 1, atomic_records,
                                       &rollback_inserted));
    CHECK(!rollback_inserted);
    CHECK(sm.message_count() == before_rollback);
}

static void test_cluster_delivery_retry() {
    std::printf("== ClusterManager 持久指数退避重试测试 ==\n");
    ClusterManager cluster;
    cluster.init_node("unit_node", "127.0.0.1", 19000);
    // TCP 端口 1 在测试环境中应快速拒绝连接，用于验证失败重试路径。
    cluster.add_peer("127.0.0.1:1");
    cluster.start();
    cluster.broadcast_event("unit_test", json{{"value", 1}});

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    ClusterDeliveryStats stats;
    do {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        stats = cluster.delivery_stats();
    } while (stats.failed == 0 && std::chrono::steady_clock::now() < deadline);

    CHECK(stats.enqueued == 1);
    CHECK(stats.delivered == 0);
    CHECK(stats.retries == 2);
    CHECK(stats.failed == 1);
    CHECK(stats.dropped == 0);
    CHECK(stats.queued == 1);
    cluster.stop();
}

static void test_cluster_external_sink() {
    std::printf("== ClusterManager 外部持久化 Sink 测试 ==\n");
    const std::string db_file = "build/test_external_sink.db";
    std::error_code ec;
    std::filesystem::remove(db_file, ec);
    StorageManager storage(db_file);
    CHECK(storage.init());

    std::atomic<int> received{0};
    ClusterManager cluster;
    cluster.init_node("sink_node", "127.0.0.1", 19001);
    cluster.set_outbox_storage(&storage);
    cluster.register_delivery_sink("sink://unit", [&received](const json& envelope) {
        if (envelope.value("type", "") == "unit_sink") received.fetch_add(1);
        return true;
    });
    cluster.start();
    cluster.broadcast_event("unit_sink", json{{"value", 42}});

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (received.load() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(received.load() == 1);
    CHECK(cluster.delivery_stats().delivered == 1);
    CHECK(storage.cluster_outbox_count() == 0);
    cluster.stop();
}

int main() {
    test_user_manager();
    test_user_accounts_and_tokens();
    test_ws_handler_basics();
    test_ws_handler_sink();
    test_rate_limiter();
    test_storage_search_and_recall();
    test_cluster_delivery_retry();
    test_cluster_external_sink();

    std::printf("\n%s\n", g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED");
    std::printf("failures: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
