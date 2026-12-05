#pragma once
#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <mutex>
#include <thread>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include "chat/types.hpp"

namespace chat {

class StorageManager;

// 分布式节点元信息
struct ClusterNode {
    std::string node_id;
    std::string host;
    int port{0};
    std::string base_url;
    bool alive{false};
    int64_t last_heartbeat_ms{0};
    int64_t latency_ms{0};
    int online_users{0};

    json to_json() const {
        return json{
            {"node_id", node_id},
            {"host", host},
            {"port", port},
            {"base_url", base_url},
            {"alive", alive},
            {"last_heartbeat_ms", last_heartbeat_ms},
            {"latency_ms", latency_ms},
            {"online_users", online_users}
        };
    }
};

struct ClusterDeliveryStats {
    uint64_t enqueued{0};
    uint64_t delivered{0};
    uint64_t retries{0};
    uint64_t failed{0};
    uint64_t dropped{0};
    std::size_t queued{0};
    std::size_t durable_pending{0};
};

// ClusterManager：集群消息总线、跨节点事件发布订阅与健康保活管理器
class ClusterManager {
public:
    using EventDispatchFn = std::function<void(const std::string& type, const json& data)>;

    ClusterManager();
    ~ClusterManager();

    // 初始化本节点信息
    void init_node(const std::string& node_id, const std::string& host, int port);

    // 添加对等节点 (如 "http://127.0.0.1:8081" 或 "127.0.0.1:8081")
    void add_peer(const std::string& peer_url);

    // 设置节点间共享令牌；集群启动前调用。
    void set_shared_token(std::string token);

    // 绑定本地持久化层，使待投递事件可在进程重启后恢复。
    void set_outbox_storage(StorageManager* storage);

    // 注册持久化的外部事件投递目标（例如 PostgreSQL/Redis）。
    void register_delivery_sink(const std::string& sink_url,
                                std::function<bool(const json&)> handler);

    // 启动心跳保活检测后台线程
    void start();

    // 停止心跳检测
    void stop();

    // 注册收到跨节点事件后的本地分发回调
    void set_event_dispatcher(EventDispatchFn fn);

    // 跨节点广播事件至其他对等节点
    void broadcast_event(const std::string& type, const json& data);

    // 在同一 SQLite 事务中持久化消息与 Outbox，提交后再激活异步投递。
    bool persist_message_and_broadcast(const std::string& type, const json& data,
                                       int is_read, bool* inserted_out = nullptr,
                                       const json* wire_data = nullptr);

    // 在同一 SQLite 事务中撤回消息并写入 Outbox。
    bool recall_message_and_broadcast(const std::string& msg_id,
                                      const std::string& operator_name,
                                      bool is_admin,
                                      std::string& err_msg,
                                      json& recalled_msg_out);

    // 处理从其他节点接收到的集群事件，执行去重并本地分发
    // 返回 true 表示新事件并已处理，false 表示环路或重复事件已被丢弃
    bool handle_incoming_event(const std::string& event_id,
                               const std::string& origin_node_id,
                               const std::string& type,
                               const json& data);

    // 获取当前节点 ID
    std::string node_id() const;

    // 获取当前节点端口
    int port() const;

    // 是否处于集群模式
    bool is_clustered() const;

    // 获取所有节点状态（包含本地节点）
    std::vector<ClusterNode> get_all_nodes(int local_online_users = 0) const;

    // 获取跨节点投递队列与重试统计，用于监控和容量评估。
    ClusterDeliveryStats delivery_stats() const;

private:
    struct PendingDelivery {
        std::string event_id;
        std::string base_url;
        json payload;
        unsigned int attempt{0};
        int64_t next_attempt_ms{0};
    };

    void heartbeat_loop();
    void delivery_loop();
    void restore_durable_deliveries();
    std::vector<std::string> delivery_targets() const;
    void enqueue_delivery(std::string event_id, std::string base_url, json payload,
                          bool already_persisted = false,
                          unsigned int initial_attempt = 0,
                          int64_t initial_next_attempt_ms = 0);
    bool send_event_to_peer(const std::string& base_url, const json& payload);

    std::string node_id_;
    std::string host_{"127.0.0.1"};
    int port_{0};
    std::string shared_token_;
    StorageManager* outbox_storage_{nullptr};

    mutable std::mutex sinks_mutex_;
    std::unordered_map<std::string, std::function<bool(const json&)>> delivery_sinks_;

    mutable std::mutex nodes_mutex_;
    std::vector<ClusterNode> peers_;

    mutable std::mutex dedup_mutex_;
    std::unordered_set<std::string> seen_event_ids_;
    std::vector<std::string> seen_event_order_;

    EventDispatchFn dispatcher_;

    std::atomic<bool> running_{false};
    std::thread heartbeat_thread_;
    std::thread delivery_thread_;

    mutable std::mutex delivery_mutex_;
    std::condition_variable delivery_condition_;
    std::deque<PendingDelivery> delivery_queue_;
    std::atomic<uint64_t> deliveries_enqueued_{0};
    std::atomic<uint64_t> deliveries_delivered_{0};
    std::atomic<uint64_t> delivery_retries_{0};
    std::atomic<uint64_t> deliveries_failed_{0};
    std::atomic<uint64_t> deliveries_dropped_{0};
};

} // namespace chat
