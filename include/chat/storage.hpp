#pragma once
#include <string>
#include <vector>
#include <optional>
#include <map>
#include <mutex>
#include <cstdint>
#include <atomic>
#include <nlohmann/json.hpp>
#include "chat/types.hpp"

struct sqlite3;

namespace chat {

class StorageManager {
public:
    struct ClusterOutboxRecord {
        std::string event_id;
        std::string peer_url;
        std::string payload_json;
        unsigned int attempt_count{0};
        int64_t next_attempt_at{0};
        int64_t created_at{0};
    };

    explicit StorageManager(const std::string& db_path = "data/chatroom.db");
    ~StorageManager();

    // 禁止拷贝，允许移动
    StorageManager(const StorageManager&) = delete;
    StorageManager& operator=(const StorageManager&) = delete;
    StorageManager(StorageManager&&) noexcept;
    StorageManager& operator=(StorageManager&&) noexcept;

    // 打开数据库、建表与建索引
    bool init();

    // 当前数据库结构版本；未初始化时返回 0。
    int schema_version() const;

    // ========== 用户管理 ==========
    bool save_user(const UserAccount& user);
    bool delete_user(const std::string& username);
    std::optional<UserAccount> get_user(const std::string& username);
    std::vector<UserAccount> get_all_users();
    std::size_t user_count();
    bool update_last_login(const std::string& username, int64_t ts);
    bool set_mute(const std::string& nickname, int64_t until);
    std::optional<int64_t> muted_until(const std::string& nickname) const;

    // ========== 消息持久化与检索 ==========
    // is_read: 0 表示未读，1 表示已读
    bool save_message(const json& msg, int is_read = 0);
    // 在同一事务中写入业务消息及其跨节点 Outbox 记录。
    // inserted_out=false 表示 msg_id 已存在，此时不会创建新的 Outbox 记录。
    bool save_message_with_outbox(const json& msg, int is_read,
                                  const std::vector<ClusterOutboxRecord>& outbox_records,
                                  bool* inserted_out = nullptr);
    std::vector<json> get_recent_messages(std::size_t limit = 50,
                                          const std::string& channel = "",
                                          const std::string& group = "");
    // Authorization and the bounded text query share the database lock.
    std::optional<json> agent_history(const std::string& requester, const std::string& group);
    std::size_t message_count();
    uint64_t duplicate_message_count() const;

    // ========== 集群持久化 Outbox ==========
    bool enqueue_cluster_outbox(const ClusterOutboxRecord& record);
    std::vector<ClusterOutboxRecord> load_cluster_outbox(std::size_t limit = 10000);
    bool reschedule_cluster_outbox(const std::string& event_id,
                                   const std::string& peer_url,
                                   unsigned int attempt_count,
                                   int64_t next_attempt_at);
    bool complete_cluster_outbox(const std::string& event_id,
                                 const std::string& peer_url);
    std::size_t cluster_outbox_count() const;

    // 模糊全文搜索历史消息
    std::vector<json> search_messages(const std::string& query,
                                      const std::string& channel = "",
                                      const std::string& group = "",
                                      std::size_t limit = 50);

    // 消息撤回（2分钟时效，支持本人或管理员）
    bool recall_message(const std::string& msg_id,
                        const std::string& operator_name,
                        bool is_admin,
                        std::string& err_msg,
                        json& recalled_msg_out);
    // 在同一事务中更新撤回状态并写入各节点 Outbox。
    bool recall_message_with_outbox(const std::string& msg_id,
                                    const std::string& operator_name,
                                    bool is_admin,
                                    const std::string& event_id,
                                    const std::string& origin_node_id,
                                    const std::vector<std::string>& peer_urls,
                                    int64_t event_created_at,
                                    std::string& err_msg,
                                    json& recalled_msg_out);

    // ========== 私聊与未读消息管理 ==========
    // 获取指定接收方来自各发送方的未读消息数量统计 { "from_user": count }
    std::map<std::string, int> get_unread_counts(const std::string& to_user);
    // 获取指定用户的所有未读私聊详情
    std::vector<json> get_unread_dms(const std::string& to_user);
    std::vector<json> dm_history(const std::string& user, const std::string& peer, std::size_t limit);
    // 将 from_user 发送给 to_user 的私聊标记为已读
    bool mark_dms_read(const std::string& to_user, const std::string& from_user);

    // ========== 控制台观测与数据库变更监控 ==========
    struct DbMessageRecord {
        int64_t id = 0;
        std::string msg_id;
        std::string msg_type;
        std::string from_user;
        std::string to_user;
        std::string group_name;
        std::string channel;
        std::string text;
        std::string voice_url;
        int duration = 0;
        std::string image_url;
        int64_t timestamp = 0;
        int is_read = 0;
        bool is_recalled = false;
    };
    std::vector<DbMessageRecord> get_db_messages(int64_t since_id = 0, std::size_t limit = 50);

    // ========== 历史数据平滑迁移 ==========
    // 如果 SQLite 为空，自动从旧 JSON/JSONL 文件迁移数据
    void migrate_from_json_files(const std::string& users_json_path = "data/users.json",
                                 const std::string& messages_jsonl_path = "data/messages.jsonl");

    json group_command(const std::string& actor, const std::string& action,
                       const std::string& group, const std::string& target = "",
                       const std::string& reason = "");
    std::vector<std::string> group_members(const std::string& group);
    bool is_group_member(const std::string& group, const std::string& username);
    void recover_legacy_groups();
    std::optional<std::string> message_group(const std::string& message_id);
    json contact_command(const std::string& actor, const std::string& action,
                         const std::string& value, const std::string& reason = "");

private:
    std::string db_path_;
    sqlite3* db_{nullptr};
    mutable std::mutex db_mutex_;
    std::atomic<uint64_t> duplicate_messages_{0};

    bool execute_sql(const std::string& sql);
    bool create_tables_and_indexes();
    bool column_exists(const std::string& table, const std::string& column) const;
    bool record_migration(int version, const std::string& name);
};

} // namespace chat
