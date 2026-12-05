#include "chat/cluster_manager.hpp"
#include "chat/storage.hpp"
#include "httplib.h"

#include <iostream>
#include <random>
#include <chrono>
#include <algorithm>

namespace chat {

namespace {

constexpr std::size_t kMaxDeliveryQueueSize = 10000;
constexpr unsigned int kImmediateDeliveryAttempts = 3;

int64_t retry_delay_ms(unsigned int completed_attempts) {
    // 前两次快速重试；后续持续指数退避，最长 30s，无需重启进程。
    if (completed_attempts <= 1) return 100;
    if (completed_attempts == 2) return 500;
    const unsigned int shift = std::min(completed_attempts - 3, 4U);
    return std::min<int64_t>(2000LL << shift, 30000LL);
}

inline std::string gen_random_hex(size_t len) {
    static thread_local std::mt19937_64 rng(std::random_device{}());
    static const char hex_digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        s.push_back(hex_digits[rng() % 16]);
    }
    return s;
}

// 规范化 URL 为 "http://host:port" 并解析
bool parse_peer_url(std::string_view raw, std::string& host_out, int& port_out, std::string& base_url_out) {
    std::string s(raw);
    if (s.rfind("http://", 0) == 0) {
        s = s.substr(7);
    } else if (s.rfind("https://", 0) == 0) {
        s = s.substr(8);
    }
    // 去除末尾斜杠
    while (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    auto colon = s.find(':');
    if (colon == std::string::npos) return false;
    host_out = s.substr(0, colon);
    if (host_out.empty()) host_out = "127.0.0.1";
    try {
        port_out = std::stoi(s.substr(colon + 1));
    } catch (...) {
        return false;
    }
    base_url_out = "http://" + host_out + ":" + std::to_string(port_out);
    return true;
}

} // namespace

ClusterManager::ClusterManager() = default;

ClusterManager::~ClusterManager() {
    stop();
}

void ClusterManager::init_node(const std::string& node_id, const std::string& host, int port) {
    node_id_ = node_id.empty() ? ("node_" + std::to_string(port) + "_" + gen_random_hex(4)) : node_id;
    host_ = host.empty() ? "127.0.0.1" : host;
    port_ = port;
}

void ClusterManager::add_peer(const std::string& peer_url) {
    std::string host;
    int port = 0;
    std::string base_url;
    if (!parse_peer_url(peer_url, host, port, base_url)) {
        std::cerr << "[Cluster] 无法解析对等节点地址: " << peer_url << '\n';
        return;
    }

    // 避免将自身作为对等节点
    if ((host == "127.0.0.1" || host == "localhost" || host == host_) && port == port_) {
        return;
    }

    std::lock_guard<std::mutex> lock(nodes_mutex_);
    for (const auto& p : peers_) {
        if (p.port == port && (p.host == host || (p.host == "127.0.0.1" && host == "localhost"))) {
            return; // 已存在
        }
    }

    ClusterNode node;
    node.node_id = "node_" + std::to_string(port);
    node.host = host;
    node.port = port;
    node.base_url = base_url;
    node.alive = false;
    peers_.push_back(std::move(node));

    std::cout << "[Cluster] 注册对等节点: " << base_url << '\n';
}

void ClusterManager::set_shared_token(std::string token) {
    shared_token_ = std::move(token);
}

void ClusterManager::set_outbox_storage(StorageManager* storage) {
    outbox_storage_ = storage;
}

void ClusterManager::register_delivery_sink(
    const std::string& sink_url, std::function<bool(const json&)> handler) {
    if (!sink_url.starts_with("sink://") || !handler) return;
    std::lock_guard<std::mutex> lock(sinks_mutex_);
    delivery_sinks_[sink_url] = std::move(handler);
}

std::vector<std::string> ClusterManager::delivery_targets() const {
    std::vector<std::string> targets;
    {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        targets.reserve(peers_.size());
        for (const auto& peer : peers_) targets.push_back(peer.base_url);
    }
    {
        std::lock_guard<std::mutex> lock(sinks_mutex_);
        targets.reserve(targets.size() + delivery_sinks_.size());
        for (const auto& [sink_url, handler] : delivery_sinks_) {
            (void)handler;
            targets.push_back(sink_url);
        }
    }
    return targets;
}

void ClusterManager::start() {
    if (running_.exchange(true)) return;
    bool has_peers = false;
    {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        has_peers = !peers_.empty();
    }
    if (!has_peers) {
        std::cout << "[Cluster] 未配置其他集群对等节点，运行于单机独立模式\n";
    } else {
        std::cout << "[Cluster] 启动分布式集群网格，本节点: " << node_id_ << " (端口 " << port_ << ")\n";
    }
    heartbeat_thread_ = std::thread(&ClusterManager::heartbeat_loop, this);
    restore_durable_deliveries();
    delivery_thread_ = std::thread(&ClusterManager::delivery_loop, this);
}

void ClusterManager::stop() {
    if (!running_.exchange(false)) return;
    delivery_condition_.notify_all();
    if (heartbeat_thread_.joinable()) {
        heartbeat_thread_.join();
    }
    if (delivery_thread_.joinable()) {
        delivery_thread_.join();
    }
}

void ClusterManager::set_event_dispatcher(EventDispatchFn fn) {
    dispatcher_ = std::move(fn);
}

void ClusterManager::broadcast_event(const std::string& type, const json& data) {
    std::vector<std::string> target_urls = delivery_targets();
    if (target_urls.empty()) return;

    const std::string event_id = node_id_ + "_" + std::to_string(now_ms()) + "_" + gen_random_hex(6);

    // 本地记录已见，防止环路反弹
    {
        std::lock_guard<std::mutex> lock(dedup_mutex_);
        seen_event_ids_.insert(event_id);
        seen_event_order_.push_back(event_id);
        if (seen_event_order_.size() > 10000) {
            for (size_t i = 0; i < 2000; ++i) {
                seen_event_ids_.erase(seen_event_order_[i]);
            }
            seen_event_order_.erase(seen_event_order_.begin(), seen_event_order_.begin() + 2000);
        }
    }

    const json payload{
        {"event_id", event_id},
        {"origin_node_id", node_id_},
        {"type", type},
        {"data", data},
        {"ts", now_ms()}
    };

    for (const auto& url : target_urls) {
        enqueue_delivery(event_id, url, payload);
    }
}

bool ClusterManager::persist_message_and_broadcast(const std::string& type,
                                                   const json& data,
                                                   int is_read,
                                                   bool* inserted_out, const json* wire_data) {
    if (inserted_out != nullptr) *inserted_out = false;
    if (outbox_storage_ == nullptr) return false;

    std::vector<std::string> target_urls = delivery_targets();
    if (target_urls.empty()) {
        return outbox_storage_->save_message_with_outbox(data, is_read, {},
                                                         inserted_out);
    }

    const int64_t created_at = now_ms();
    const std::string event_id = node_id_ + "_" + std::to_string(created_at) + "_" + gen_random_hex(6);
    const json payload{
        {"event_id", event_id},
        {"origin_node_id", node_id_},
        {"type", type},
        {"data", wire_data ? *wire_data : data},
        {"ts", created_at}
    };

    std::vector<StorageManager::ClusterOutboxRecord> records;
    records.reserve(target_urls.size());
    const std::string payload_json = payload.dump();
    for (const auto& url : target_urls) {
        records.push_back(StorageManager::ClusterOutboxRecord{
            event_id, url, payload_json, 0, created_at, created_at});
    }

    bool inserted = false;
    if (!outbox_storage_->save_message_with_outbox(data, is_read, records, &inserted)) {
        return false;
    }
    if (inserted_out != nullptr) *inserted_out = inserted;
    if (!inserted) return true;

    {
        std::lock_guard<std::mutex> lock(dedup_mutex_);
        seen_event_ids_.insert(event_id);
        seen_event_order_.push_back(event_id);
        if (seen_event_order_.size() > 10000) {
            for (size_t i = 0; i < 2000; ++i) {
                seen_event_ids_.erase(seen_event_order_[i]);
            }
            seen_event_order_.erase(seen_event_order_.begin(), seen_event_order_.begin() + 2000);
        }
    }
    for (const auto& url : target_urls) {
        enqueue_delivery(event_id, url, payload, true);
    }
    return true;
}

bool ClusterManager::recall_message_and_broadcast(
    const std::string& msg_id, const std::string& operator_name, bool is_admin,
    std::string& err_msg, json& recalled_msg_out) {
    if (outbox_storage_ == nullptr) {
        err_msg = "持久化层未初始化";
        return false;
    }

    std::vector<std::string> target_urls = delivery_targets();

    const int64_t created_at = now_ms();
    const std::string event_id = node_id_ + "_" + std::to_string(created_at)
                               + "_" + gen_random_hex(6);
    if (!outbox_storage_->recall_message_with_outbox(
            msg_id, operator_name, is_admin, event_id, node_id_, target_urls,
            created_at, err_msg, recalled_msg_out)) {
        return false;
    }
    if (target_urls.empty()) return true;

    const json payload{
        {"event_id", event_id},
        {"origin_node_id", node_id_},
        {"type", "recall"},
        {"data", recalled_msg_out},
        {"ts", created_at}
    };
    {
        std::lock_guard<std::mutex> lock(dedup_mutex_);
        seen_event_ids_.insert(event_id);
        seen_event_order_.push_back(event_id);
        if (seen_event_order_.size() > 10000) {
            for (size_t i = 0; i < 2000; ++i) {
                seen_event_ids_.erase(seen_event_order_[i]);
            }
            seen_event_order_.erase(seen_event_order_.begin(),
                                    seen_event_order_.begin() + 2000);
        }
    }
    for (const auto& url : target_urls) {
        enqueue_delivery(event_id, url, payload, true);
    }
    return true;
}

void ClusterManager::restore_durable_deliveries() {
    if (outbox_storage_ == nullptr) return;
    for (const auto& record : outbox_storage_->load_cluster_outbox(kMaxDeliveryQueueSize)) {
        try {
            enqueue_delivery(record.event_id, record.peer_url,
                             json::parse(record.payload_json), true,
                             record.attempt_count, record.next_attempt_at);
        } catch (...) {
            deliveries_dropped_.fetch_add(1);
            outbox_storage_->complete_cluster_outbox(record.event_id, record.peer_url);
        }
    }
}

void ClusterManager::enqueue_delivery(std::string event_id, std::string base_url,
                                      json payload, bool already_persisted,
                                      unsigned int initial_attempt,
                                      int64_t initial_next_attempt_ms) {
    const int64_t created_at = now_ms();
    if (!already_persisted && outbox_storage_ != nullptr) {
        const StorageManager::ClusterOutboxRecord record{
            event_id, base_url, payload.dump(), 0, created_at, created_at};
        if (!outbox_storage_->enqueue_cluster_outbox(record)) {
            deliveries_dropped_.fetch_add(1);
            return;
        }
    }
    {
        std::lock_guard<std::mutex> lock(delivery_mutex_);
        if (delivery_queue_.size() >= kMaxDeliveryQueueSize) {
            deliveries_dropped_.fetch_add(1);
            return;
        }
        delivery_queue_.push_back(PendingDelivery{
            std::move(event_id), std::move(base_url), std::move(payload),
            initial_attempt,
            initial_next_attempt_ms > 0 ? initial_next_attempt_ms : created_at});
        deliveries_enqueued_.fetch_add(1);
    }
    delivery_condition_.notify_one();
}

void ClusterManager::delivery_loop() {
    while (true) {
        PendingDelivery delivery;
        {
            std::unique_lock<std::mutex> lock(delivery_mutex_);
            delivery_condition_.wait(lock, [this] {
                return !running_.load() || !delivery_queue_.empty();
            });
            if (!running_.load()) {
                deliveries_dropped_.fetch_add(delivery_queue_.size());
                delivery_queue_.clear();
                return;
            }

            const auto next = std::min_element(
                delivery_queue_.begin(), delivery_queue_.end(),
                [](const PendingDelivery& lhs, const PendingDelivery& rhs) {
                    return lhs.next_attempt_ms < rhs.next_attempt_ms;
                });
            const int64_t wait_ms = next->next_attempt_ms - now_ms();
            if (wait_ms > 0) {
                delivery_condition_.wait_for(lock, std::chrono::milliseconds(wait_ms));
                continue;
            }
            delivery = std::move(*next);
            delivery_queue_.erase(next);
        }

        if (send_event_to_peer(delivery.base_url, delivery.payload)) {
            if (outbox_storage_ != nullptr) {
                outbox_storage_->complete_cluster_outbox(delivery.event_id, delivery.base_url);
            }
            deliveries_delivered_.fetch_add(1);
            continue;
        }

        ++delivery.attempt;
        delivery.next_attempt_ms = now_ms() + retry_delay_ms(delivery.attempt);
        if (delivery.attempt < kImmediateDeliveryAttempts) {
            delivery_retries_.fetch_add(1);
        } else {
            deliveries_failed_.fetch_add(1);
        }
        if (outbox_storage_ != nullptr) {
            outbox_storage_->reschedule_cluster_outbox(
                delivery.event_id, delivery.base_url,
                delivery.attempt, delivery.next_attempt_ms);
        }
        if (!running_.load()) continue;
        {
            std::lock_guard<std::mutex> lock(delivery_mutex_);
            delivery_queue_.push_back(std::move(delivery));
        }
        delivery_condition_.notify_one();
    }
}

bool ClusterManager::send_event_to_peer(const std::string& base_url, const json& payload) {
    if (base_url.starts_with("sink://")) {
        std::function<bool(const json&)> handler;
        {
            std::lock_guard<std::mutex> lock(sinks_mutex_);
            const auto it = delivery_sinks_.find(base_url);
            if (it == delivery_sinks_.end()) return false;
            handler = it->second;
        }
        try {
            return handler(payload);
        } catch (...) {
            return false;
        }
    }
    try {
        httplib::Client cli(base_url);
        cli.set_connection_timeout(std::chrono::milliseconds(500));
        cli.set_read_timeout(payload.value("type", "") == "file"
            ? std::chrono::seconds(120) : std::chrono::seconds(1));
        httplib::Headers headers;
        if (!shared_token_.empty()) headers.emplace("X-Cluster-Token", shared_token_);
        auto res = cli.Post("/api/cluster/event", headers, payload.dump(), "application/json");
        return res && res->status >= 200 && res->status < 300;
    } catch (...) {
        return false;
    }
}

bool ClusterManager::handle_incoming_event(const std::string& event_id,
                                          const std::string& origin_node_id,
                                          const std::string& type,
                                          const json& data) {
    // 来源是自身则拦截丢弃，避免循环广播风暴
    if (origin_node_id == node_id_) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(dedup_mutex_);
        if (seen_event_ids_.contains(event_id)) {
            return false; // 重复事件已过滤
        }
        seen_event_ids_.insert(event_id);
        seen_event_order_.push_back(event_id);
        if (seen_event_order_.size() > 10000) {
            for (size_t i = 0; i < 2000; ++i) {
                seen_event_ids_.erase(seen_event_order_[i]);
            }
            seen_event_order_.erase(seen_event_order_.begin(), seen_event_order_.begin() + 2000);
        }
    }

    // 本地回调分发
    try {
        if (dispatcher_) dispatcher_(type, data);
    } catch (...) {
        std::lock_guard<std::mutex> lock(dedup_mutex_);
        seen_event_ids_.erase(event_id);
        const auto entry = std::find(seen_event_order_.begin(), seen_event_order_.end(), event_id);
        if (entry != seen_event_order_.end()) seen_event_order_.erase(entry);
        throw;
    }
    return true;
}

std::string ClusterManager::node_id() const {
    return node_id_;
}

int ClusterManager::port() const {
    return port_;
}

bool ClusterManager::is_clustered() const {
    std::lock_guard<std::mutex> lock(nodes_mutex_);
    return !peers_.empty();
}

std::vector<ClusterNode> ClusterManager::get_all_nodes(int local_online_users) const {
    std::vector<ClusterNode> result;

    // 本节点
    ClusterNode self_node;
    self_node.node_id = node_id_;
    self_node.host = host_;
    self_node.port = port_;
    self_node.base_url = "http://" + host_ + ":" + std::to_string(port_);
    self_node.alive = true;
    self_node.last_heartbeat_ms = now_ms();
    self_node.latency_ms = 0;
    self_node.online_users = local_online_users;
    result.push_back(std::move(self_node));

    // 对等节点
    {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        for (const auto& p : peers_) {
            result.push_back(p);
        }
    }
    return result;
}

ClusterDeliveryStats ClusterManager::delivery_stats() const {
    std::size_t queued = 0;
    {
        std::lock_guard<std::mutex> lock(delivery_mutex_);
        queued = delivery_queue_.size();
    }
    return ClusterDeliveryStats{
        deliveries_enqueued_.load(), deliveries_delivered_.load(),
        delivery_retries_.load(), deliveries_failed_.load(),
        deliveries_dropped_.load(), queued,
        outbox_storage_ == nullptr ? 0 : outbox_storage_->cluster_outbox_count()};
}

void ClusterManager::heartbeat_loop() {
    while (running_) {
        std::vector<ClusterNode> copy_peers;
        {
            std::lock_guard<std::mutex> lock(nodes_mutex_);
            copy_peers = peers_;
        }

        for (auto& peer : copy_peers) {
            if (!running_) break;
            const int64_t t_start = now_ms();
            bool is_alive = false;
            int online = 0;
            std::string reported_id;

            try {
                httplib::Client cli(peer.base_url);
                cli.set_connection_timeout(std::chrono::milliseconds(1000));
                cli.set_read_timeout(std::chrono::milliseconds(1000));
                auto res = cli.Get("/api/cluster/ping");
                if (res && res->status == 200) {
                    is_alive = true;
                    try {
                        auto j = json::parse(res->body);
                        online = j.value("online_users", 0);
                        reported_id = j.value("node_id", "");
                    } catch (...) {}
                }
            } catch (...) {
                is_alive = false;
            }

            const int64_t t_latency = is_alive ? (now_ms() - t_start) : 9999;

            // 回写状态
            {
                std::lock_guard<std::mutex> lock(nodes_mutex_);
                for (auto& p : peers_) {
                    if (p.base_url == peer.base_url) {
                        p.alive = is_alive;
                        p.latency_ms = t_latency;
                        if (is_alive) {
                            p.last_heartbeat_ms = now_ms();
                            p.online_users = online;
                            if (!reported_id.empty()) p.node_id = reported_id;
                        }
                        break;
                    }
                }
            }
        }

        // 心跳休眠 2 秒
        for (int i = 0; i < 20 && running_; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

} // namespace chat
