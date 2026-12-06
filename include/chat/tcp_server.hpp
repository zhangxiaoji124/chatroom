#pragma once

#include "chat/session_transport.hpp"

#include <memory>

namespace chat {

// Receives length-prefixed UTF-8 JSON over an IPv4 TCP listener.
// start() and destruction are owned by the ChatServer listener thread.
class TcpServer {
public:
    using SessionHandler = std::function<void(const std::string&, int, const FrameReader&,
                                              const FrameSender&)>;

    explicit TcpServer(SessionHandler handle_session);
    ~TcpServer();
    bool start(const std::string& host, int port);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace chat
