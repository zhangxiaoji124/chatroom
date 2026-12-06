#include "chat/server.hpp"
#include <cstdlib>
#include <charconv>
#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <atomic>
#include <chrono>
#include <csignal>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
std::atomic<bool> shutdown_requested{false};

void handle_shutdown_signal(int) {
    shutdown_requested.store(true);
}
} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    DWORD console_mode = 0;
    if (GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &console_mode)) {
        SetConsoleOutputCP(CP_UTF8);
    }
#endif
    int port = 8080;
    if (const char* env_p = std::getenv("PORT")) {
        port = std::atoi(env_p);
    }

    std::string node_id;
    int tcp_port = 0;
    std::string tcp_host = "127.0.0.1";
    std::vector<std::string> peers;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--tcp-port" || arg == "--tcp-host") {
            if (i + 1 >= argc) {
                std::cerr << arg << " requires a value\n";
                return 2;
            }
            const std::string value = argv[++i];
            if (arg == "--tcp-host") {
                tcp_host = value;
            } else {
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, tcp_port);
                if (parsed.ec != std::errc{} || parsed.ptr != end || tcp_port < 0 || tcp_port > 65535) {
                    std::cerr << "--tcp-port must be between 0 and 65535\n";
                    return 2;
                }
            }
        } else if (arg == "--peers" && i + 1 < argc) {
            std::string peers_str = argv[++i];
            std::stringstream ss(peers_str);
            std::string item;
            while (std::getline(ss, item, ',')) {
                if (!item.empty()) peers.push_back(item);
            }
        } else if (arg == "--peer" && i + 1 < argc) {
            peers.push_back(argv[++i]);
        } else if (arg == "--node-id" && i + 1 < argc) {
            node_id = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else if (arg == "-h" || arg == "--help") {
            std::cout << "Usage: chatroom_server_v2 [port] [--node-id <id>] [--peers <url1,url2,...>] [--peer <url>]\n";
            std::cout << "  --tcp-port <port>  Enable native TCP (0 disables it)\n"
                         "  --tcp-host <IPv4> Bind native TCP (default 127.0.0.1)\n";
            return 0;
        } else if (i == 1 && arg[0] != '-') {
            int p = std::atoi(argv[1]);
            if (p > 0 && p <= 65535) port = p;
        }
    }

    if (port <= 0 || port > 65535) {
        port = 8080;
    }

    if (node_id.empty()) {
        node_id = "node_" + std::to_string(port);
    }

    std::cout << "========================================\n";
    std::cout << "  分布式多节点聊天室服务 (Distributed Mesh)\n";
    std::cout << "  Node ID : " << node_id << "\n";
    std::cout << "  Port    : " << port << "\n";
    if (!peers.empty()) {
        std::cout << "  Peers   : ";
        for (size_t i = 0; i < peers.size(); ++i) {
            std::cout << peers[i] << (i + 1 < peers.size() ? ", " : "");
        }
        std::cout << "\n";
    } else {
        std::cout << "  Mode    : Standalone (单机模式)\n";
    }
    std::cout << "========================================\n";

    chat::ChatServer server(port, node_id, peers);
    std::signal(SIGINT, handle_shutdown_signal);
    std::signal(SIGTERM, handle_shutdown_signal);

    std::atomic<bool> server_finished{false};
    bool server_ok = false;
    std::thread server_thread([&] {
        server_ok = server.run(tcp_port, tcp_host);
        server_finished.store(true);
    });

    while (!shutdown_requested.load() && !server_finished.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (shutdown_requested.load()) {
        std::cout << "Shutdown requested; draining server...\n";
        server.stop();
    }
    if (server_thread.joinable()) server_thread.join();
    return server_ok ? 0 : 1;
}
