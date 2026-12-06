#include "chat/tcp_server.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <iostream>
#include <list>
#include <mutex>
#include <thread>
#include <utility>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
constexpr int shutdown_both = SD_BOTH;
constexpr int send_flags = 0;
void close_socket(Socket fd) { closesocket(fd); }
bool nonblocking(Socket fd) {
    u_long enabled = 1;
    return ioctlsocket(fd, FIONBIO, &enabled) == 0;
}
bool retry_io() {
    const auto error = WSAGetLastError();
    return error == WSAEINTR || error == WSAEWOULDBLOCK;
}
#else
using Socket = int;
constexpr Socket invalid_socket = -1;
constexpr int shutdown_both = SHUT_RDWR;
#ifdef MSG_NOSIGNAL
constexpr int send_flags = MSG_NOSIGNAL;
#else
constexpr int send_flags = 0;
#endif
void close_socket(Socket fd) { close(fd); }
bool nonblocking(Socket fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}
bool retry_io() { return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK; }
#endif

constexpr std::uint32_t max_request = 256 * 1024;
constexpr std::uint32_t max_response = 8 * 1024 * 1024;
constexpr std::size_t max_clients = 64;

int wait_socket(Socket fd, bool write, int timeout_ms) {
#ifdef _WIN32
    fd_set sockets;
    FD_ZERO(&sockets);
    FD_SET(fd, &sockets);
    timeval timeout{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    return select(0, write ? nullptr : &sockets, write ? &sockets : nullptr,
                  nullptr, timeout_ms < 0 ? nullptr : &timeout);
#else
    pollfd entry{fd, static_cast<short>(write ? POLLOUT : POLLIN), 0};
    return poll(&entry, 1, timeout_ms);
#endif
}

bool wait_until(Socket fd, bool write, Clock::time_point deadline) {
    while (true) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining <= 0ms) return false;
        const int result = wait_socket(fd, write, static_cast<int>(remaining.count()));
        if (result >= 0 || !retry_io()) return result > 0;
    }
}

bool read_exact(Socket fd, char* data, std::size_t size, Clock::time_point deadline) {
    while (size && wait_until(fd, false, deadline)) {
        const auto count = recv(fd, data, static_cast<int>(size), 0);
        if (count < 0 && retry_io()) continue;
        if (count <= 0) return false;
        data += count;
        size -= count;
    }
    return size == 0;
}

bool write_exact(Socket fd, const char* data, std::size_t size, Clock::time_point deadline) {
    while (size && wait_until(fd, true, deadline)) {
        const auto count = send(fd, data, static_cast<int>(size), send_flags);
        if (count < 0 && retry_io()) continue;
        if (count <= 0) return false;
        data += count;
        size -= count;
    }
    return size == 0;
}

chat::FrameRead read_frame(Socket fd, std::string& payload) {
    int ready;
    do {
        ready = wait_socket(fd, false, -1);
    } while (ready < 0 && retry_io());
    if (ready <= 0) return chat::FrameRead::closed;

    const auto deadline = Clock::now() + 15s;
    std::uint32_t header = 0;
    if (!read_exact(fd, reinterpret_cast<char*>(&header), sizeof(header), deadline)) {
        return chat::FrameRead::closed;
    }
    const auto length = ntohl(header);
    if (length == 0 || length > max_request) return chat::FrameRead::closed;

    payload.resize(length);
    return read_exact(fd, payload.data(), payload.size(), deadline)
        ? chat::FrameRead::text : chat::FrameRead::closed;
}

} // namespace

namespace chat {

struct TcpServer::State {
    struct Client {
        explicit Client(Socket fd) : socket(fd) {}
        ~Client() {
            if (worker.joinable()) worker.join();
            close_socket(socket);
        }
        Socket socket;
        std::atomic<bool> done{false};
        std::thread worker;
    };

    explicit State(SessionHandler handler) : handle_session(std::move(handler)) {}
    ~State() {
        stopping = true;
        if (listener_worker.joinable()) listener_worker.join();
        if (listener != invalid_socket) close_socket(listener);
        for (const auto& client : clients) shutdown(client.socket, shutdown_both);
        clients.clear();
#ifdef _WIN32
        if (winsock_ready) WSACleanup();
#endif
    }

    void accept_clients() {
        while (!stopping) {
            clients.remove_if([](const Client& client) { return client.done.load(); });
            const int ready = wait_socket(listener, false, 200);
            if (ready == 0 || (ready < 0 && retry_io())) continue;
            if (ready < 0 || stopping) break;

            sockaddr_in remote{};
#ifdef _WIN32
            int size = sizeof(remote);
#else
            socklen_t size = sizeof(remote);
#endif
            const Socket fd = accept(listener, reinterpret_cast<sockaddr*>(&remote), &size);
            if (fd == invalid_socket) continue;
#ifdef SO_NOSIGPIPE
            const int enabled = 1;
            if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0) {
                close_socket(fd);
                continue;
            }
#endif
            if (clients.size() >= max_clients || !nonblocking(fd)) {
                close_socket(fd);
                continue;
            }

            try {
                auto& client = clients.emplace_back(fd);
                try {
                    client.worker = std::thread([this, &client, remote] { serve(client, remote); });
                } catch (...) {
                    clients.pop_back();
                }
            } catch (...) {
                close_socket(fd);
            }
        }
    }

    void serve(Client& client, const sockaddr_in& remote) {
        const Socket fd = client.socket;
        std::mutex send_mutex;
        try {
            std::array<char, INET_ADDRSTRLEN> address{};
            inet_ntop(AF_INET, &remote.sin_addr, address.data(), address.size());
            handle_session(address.data(), ntohs(remote.sin_port),
                [fd](std::string& payload) { return read_frame(fd, payload); },
                [fd, &send_mutex](const std::string& payload) {
                    std::lock_guard lock(send_mutex);
                    if (payload.empty() || payload.size() > max_response) {
                        shutdown(fd, shutdown_both);
                        return false;
                    }
                    const auto header = htonl(static_cast<std::uint32_t>(payload.size()));
                    const auto deadline = Clock::now() + 2s;
                    if (write_exact(fd, reinterpret_cast<const char*>(&header), sizeof(header), deadline) &&
                        write_exact(fd, payload.data(), payload.size(), deadline)) return true;
                    shutdown(fd, shutdown_both);
                    return false;
                });
        } catch (const std::exception& error) {
            std::cerr << "TCP session failed: " << error.what() << '\n';
        }
        shutdown(fd, shutdown_both);
        client.done = true;
    }

    SessionHandler handle_session;
    Socket listener = invalid_socket;
    std::thread listener_worker;
    std::atomic<bool> stopping{false};
    std::list<Client> clients;
#ifdef _WIN32
    bool winsock_ready = false;
#endif
};

TcpServer::TcpServer(SessionHandler handle_session)
    : state_(std::make_unique<State>(std::move(handle_session))) {}

TcpServer::~TcpServer() = default;

bool TcpServer::start(const std::string& host, int port) {
    auto& state = *state_;
    if (state.listener != invalid_socket) return false;
#ifdef _WIN32
    WSADATA wsa{};
    state.winsock_ready = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    if (!state.winsock_ready) return false;
#endif
    state.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (state.listener == invalid_socket || !nonblocking(state.listener)) return false;
    const int enabled = 1;
#ifdef _WIN32
    if (setsockopt(state.listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&enabled), sizeof(enabled)) != 0) return false;
#else
    if (setsockopt(state.listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) != 0) return false;
#endif
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(static_cast<std::uint16_t>(port));
    if (inet_pton(AF_INET, host.c_str(), &local.sin_addr) != 1) {
        std::cerr << "Invalid native TCP bind address: " << host << '\n';
        return false;
    }
    if (bind(state.listener, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
#ifdef _WIN32
        const int error = WSAGetLastError();
#else
        const int error = errno;
#endif
        std::cerr << "Native TCP bind error " << error << " on " << host << ':' << port << '\n';
        return false;
    }
    if (listen(state.listener, static_cast<int>(max_clients)) != 0) return false;

    state.listener_worker = std::thread([&state] { state.accept_clients(); });
    return true;
}

} // namespace chat
