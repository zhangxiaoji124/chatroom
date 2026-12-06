#pragma once
#include <string>
#include <mutex>
#include <unordered_map>
#include <functional>
#include "chat/session_transport.hpp"
#include "chat/types.hpp"

namespace httplib { namespace ws { class WebSocket; } }

namespace chat {

// 为 WebSocket 和 TCP 会话提供共享的消息分发与广播。
class WsHandler {
public:
    using MessageSink = std::function<void(const ChatMessage&)>;

    void set_message_sink(MessageSink sink);

    // 会话返回前必须注销回调。
    void register_connection(const std::string& nickname, FrameSender send);
    void register_ws(const std::string& nickname, void* ws);

    // 移除昵称对应的连接。
    void unregister_ws(const std::string& nickname);

    // 处理一条来自 from 的文本消息：构造 ChatMessage 交给 sink，
    // 然后 broadcast 给所有连接。
    void handle_text(const std::string& from, const std::string& text);

    // 广播 ChatMessage（JSON 文本帧）。
    void broadcast(const ChatMessage& msg);

    // 广播任意 JSON 字符串文本帧（用于系统通知，如上线/离线）。
    void broadcast_raw(const std::string& json_str);

    // Serializes targeted sends with broadcasts, including AI-worker sends.
    bool send_raw(const std::string& nickname, const std::string& json_str);

    // 检查昵称是否已连接到本节点
    bool is_registered(const std::string& nickname) const;

    // 当前已注册连接数。
    size_t connection_count() const;

private:
    MessageSink sink_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, FrameSender> conns_;
};

} // namespace chat
