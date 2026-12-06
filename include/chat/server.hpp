#pragma once
#include <string>
#include <memory>
#include <vector>
#include <atomic>
#include "chat/user_manager.hpp"
#include "chat/ws_handler.hpp"
#include "chat/storage.hpp"
#include "chat/rate_limiter.hpp"
#include "chat/cluster_manager.hpp"
#include "chat/external_services.hpp"

namespace chat {

// ChatServer：聊天室协调层。
// 组合 UserManager（用户/上下线）、WsHandler（连接/广播）、StorageManager（SQLite 持久化）、
// RateLimiter（安全风控限流）与 ClusterManager（分布式跨节点集群总线）。
class ChatServer {
public:
    explicit ChatServer(int port, const std::string& node_id = "", const std::vector<std::string>& peers = {});
    ~ChatServer();

    // 启动服务器（阻塞，直到收到退出信号；Ctrl+C 退出）。
    bool run(int tcp_port = 0, const std::string& tcp_host = "127.0.0.1");

    // 线程安全地停止监听，使 run() 返回并由析构流程回收后台资源。
    void stop();
    bool running() const { return running_.load(); }

    // 供测试与扩展：暴露内部组件。
    UserManager&    users()        { return users_; }
    WsHandler&      ws()           { return ws_; }
    StorageManager& storage()      { return storage_; }
    RateLimiter&    rate_limiter() { return rate_limiter_; }
    ClusterManager& cluster()      { return cluster_; }

    // 动态添加集群节点
    void add_peer(const std::string& peer_url) { cluster_.add_peer(peer_url); }

    // 主动向对等节点发起数据追赶同步（拉取历史账号与消息）
    void catchup_from_peers();

private:
    int port_;
    std::atomic<bool> running_{false};
    StorageManager storage_;
    RateLimiter rate_limiter_;
    UserManager users_;
    WsHandler   ws_;
    ExternalServices external_services_;
    ClusterManager cluster_;

    // 注册所有 HTTP + WebSocket 路由（含集群接口 /api/cluster/*）。
    void setup_routes();
    void handle_session(const std::string& client_ip, int client_port,
                        const FrameReader& read, const FrameSender& send);
    // 消息落库（持久化至 SQLite 与 data/messages.jsonl）+ 控制台打印。
    void persist_and_log(const ChatMessage& msg);
};

} // namespace chat
