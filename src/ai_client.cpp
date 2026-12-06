#include "chat/ai_client.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iostream>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace {

#ifdef _WIN32
constexpr DWORD kCurlProcessTimeoutMs = 32000;
constexpr DWORD kPublicSourceProcessTimeoutMs = 8500;
#endif
std::atomic_uint64_t temp_file_sequence{0};

uint64_t current_process_id() {
#ifdef _WIN32
    return static_cast<uint64_t>(GetCurrentProcessId());
#else
    return static_cast<uint64_t>(getpid());
#endif
}

std::string trim_ascii(std::string value) {
    const auto is_space = [](unsigned char character) {
        return std::isspace(character) != 0;
    };
    const auto first = std::find_if_not(value.begin(), value.end(), is_space);
    if (first == value.end()) {
        return {};
    }
    const auto last = std::find_if_not(value.rbegin(), value.rend(), is_space)
                          .base();
    return std::string(first, last);
}

std::string curl_config_quote(std::string_view value) {
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('"');
    for (const char character : value) {
        if (character == '\\' || character == '"') {
            quoted.push_back('\\');
        }
        quoted.push_back(character);
    }
    quoted.push_back('"');
    return quoted;
}

#ifdef _WIN32
class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE handle) : handle_(handle) {}
    ~Handle() { reset(); }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    Handle(Handle&& other) noexcept : handle_(other.release()) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    HANDLE get() const { return handle_; }
    HANDLE release() {
        const HANDLE result = handle_;
        handle_ = nullptr;
        return result;
    }
    void reset(HANDLE handle = nullptr) {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = handle;
    }

private:
    HANDLE handle_ = nullptr;
};
#endif

class TemporaryFilePair {
public:
    TemporaryFilePair() {
        const auto id = std::to_string(current_process_id()) + "_" +
                        std::to_string(temp_file_sequence.fetch_add(1));
        const auto directory = std::filesystem::temp_directory_path();
        request_path = directory / ("chatroom_ai_request_" + id + ".json");
        response_path = directory / ("chatroom_ai_response_" + id + ".json");
    }

    ~TemporaryFilePair() {
        std::error_code error;
        std::filesystem::remove(request_path, error);
        error.clear();
        std::filesystem::remove(response_path, error);
    }

    std::filesystem::path request_path;
    std::filesystem::path response_path;
};

#ifdef _WIN32
bool write_all(HANDLE pipe, std::string_view content) {
    std::size_t offset = 0;
    while (offset < content.size()) {
        const auto remaining = content.size() - offset;
        const DWORD chunk = static_cast<DWORD>(
            std::min<std::size_t>(remaining, MAXDWORD));
        DWORD written = 0;
        if (!WriteFile(pipe, content.data() + offset, chunk, &written, nullptr) ||
            written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}
#else
bool write_all(int pipe_fd, std::string_view content) {
    std::size_t offset = 0;
    while (offset < content.size()) {
        const ssize_t written = ::write(pipe_fd, content.data() + offset,
                                        content.size() - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

std::string read_pipe(int pipe_fd) {
    std::string output;
    char buffer[1024];
    while (true) {
        const ssize_t count = ::read(pipe_fd, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        output.append(buffer, static_cast<std::size_t>(count));
    }
    return output;
}
#endif

#ifdef _WIN32
std::string read_pipe(HANDLE pipe) {
    std::string output;
    char buffer[1024];
    DWORD read = 0;
    while (ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr) && read != 0) {
        output.append(buffer, read);
    }
    return output;
}
#endif

std::optional<long> trailing_http_status(const std::string& output) {
    std::size_t end = output.size();
    while (end != 0 && std::isspace(static_cast<unsigned char>(output[end - 1]))) {
        --end;
    }
    if (end < 3) {
        return std::nullopt;
    }
    const std::string_view digits{output.data() + end - 3, 3};
    if (!std::all_of(digits.begin(), digits.end(), [](unsigned char character) {
            return std::isdigit(character) != 0;
        })) {
        return std::nullopt;
    }
    return static_cast<long>((digits[0] - '0') * 100 +
                             (digits[1] - '0') * 10 +
                             (digits[2] - '0'));
}

struct CurlResult {
    bool launched = false;
    bool timed_out = false;
    int exit_code = 1;
    std::optional<long> http_status;
    std::string body;
    std::string diagnostic;
};

std::string make_curl_config(std::string_view url, const std::string& api_key,
                             const TemporaryFilePair& files, bool post) {
    std::string config = "url = " + curl_config_quote(url) + "\n";
    if (post) {
        config += "request = \"POST\"\nheader = \"Content-Type: application/json\"\n";
        if (!api_key.empty()) {
            config += "header = " + curl_config_quote("Authorization: Bearer " + api_key) + "\n";
        }
        config += "data-binary = " + curl_config_quote("@" + files.request_path.generic_string()) + "\n";
    }
    return config + "output = " + curl_config_quote(files.response_path.generic_string()) +
           "\nconnect-timeout = 4\nmax-time = " + (post ? "30" : "7") +
           "\nmax-filesize = 524288\n"
           "silent\nshow-error\nwrite-out = \"\\n%{http_code}\"\n";
}

#ifdef _WIN32
CurlResult run_curl(std::string_view url, const std::string& api_key,
                    const std::string& request_body) {
    CurlResult result;
    TemporaryFilePair files;

    if (!request_body.empty()) {
        std::ofstream request(files.request_path,
                              std::ios::binary | std::ios::trunc);
        request.write(request_body.data(),
                      static_cast<std::streamsize>(request_body.size()));
        if (!request) {
            result.diagnostic = "cannot write curl request file";
            return result;
        }
    }

    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;

    HANDLE stdin_read_raw = nullptr;
    HANDLE stdin_write_raw = nullptr;
    HANDLE output_read_raw = nullptr;
    HANDLE output_write_raw = nullptr;
    if (!CreatePipe(&stdin_read_raw, &stdin_write_raw, &attributes, 0) ||
        !CreatePipe(&output_read_raw, &output_write_raw, &attributes, 0)) {
        if (stdin_read_raw != nullptr) CloseHandle(stdin_read_raw);
        if (stdin_write_raw != nullptr) CloseHandle(stdin_write_raw);
        if (output_read_raw != nullptr) CloseHandle(output_read_raw);
        if (output_write_raw != nullptr) CloseHandle(output_write_raw);
        result.diagnostic = "cannot create curl pipes";
        return result;
    }

    Handle stdin_read{stdin_read_raw};
    Handle stdin_write{stdin_write_raw};
    Handle output_read{output_read_raw};
    Handle output_write{output_write_raw};
    SetHandleInformation(stdin_write.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(output_read.get(), HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = stdin_read.get();
    startup.hStdOutput = output_write.get();
    startup.hStdError = output_write.get();

    PROCESS_INFORMATION process{};
    std::vector<wchar_t> command{
        L'c', L'u', L'r', L'l', L'.', L'e', L'x', L'e', L' ', L'-', L'q', L' ', L'-', L'-',
        L'c', L'o', L'n', L'f', L'i', L'g', L' ', L'-', L'\0'};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        result.diagnostic = "cannot start curl.exe";
        return result;
    }
    result.launched = true;
    Handle process_handle{process.hProcess};
    Handle thread_handle{process.hThread};
    stdin_read.reset();
    output_write.reset();

    const std::string config = make_curl_config(url, api_key, files, !request_body.empty());

    const bool config_written = write_all(stdin_write.get(), config);
    stdin_write.reset();
    if (!config_written) {
        TerminateProcess(process_handle.get(), 1);
        WaitForSingleObject(process_handle.get(), 1000);
        result.diagnostic = "cannot send configuration to curl";
        return result;
    }

    const DWORD wait_result = WaitForSingleObject(
        process_handle.get(), request_body.empty() ? kPublicSourceProcessTimeoutMs : kCurlProcessTimeoutMs);
    if (wait_result == WAIT_TIMEOUT) {
        result.timed_out = true;
        TerminateProcess(process_handle.get(), 1);
        WaitForSingleObject(process_handle.get(), 1000);
    }
    DWORD process_exit_code = 1;
    GetExitCodeProcess(process_handle.get(), &process_exit_code);
    result.exit_code = static_cast<int>(process_exit_code);
    result.diagnostic = trim_ascii(read_pipe(output_read.get()));
    result.http_status = trailing_http_status(result.diagnostic);

    std::ifstream response(files.response_path, std::ios::binary);
    if (response) {
        result.body.assign(std::istreambuf_iterator<char>(response),
                           std::istreambuf_iterator<char>());
    }
    return result;
}
#else
CurlResult run_curl(std::string_view url, const std::string& api_key,
                    const std::string& request_body) {
    CurlResult result;
    TemporaryFilePair files;
    if (!request_body.empty()) {
        std::ofstream request(files.request_path, std::ios::binary | std::ios::trunc);
        request.write(request_body.data(), static_cast<std::streamsize>(request_body.size()));
        if (!request) {
            result.diagnostic = "cannot write curl request file";
            return result;
        }
    }

    int input_pipe[2] = {-1, -1};
    int output_pipe[2] = {-1, -1};
    if (::pipe(input_pipe) != 0 || ::pipe(output_pipe) != 0) {
        if (input_pipe[0] >= 0) ::close(input_pipe[0]);
        if (input_pipe[1] >= 0) ::close(input_pipe[1]);
        if (output_pipe[0] >= 0) ::close(output_pipe[0]);
        if (output_pipe[1] >= 0) ::close(output_pipe[1]);
        result.diagnostic = "cannot create curl pipes";
        return result;
    }

    const pid_t child = ::fork();
    if (child < 0) {
        for (const int fd : {input_pipe[0], input_pipe[1], output_pipe[0], output_pipe[1]}) ::close(fd);
        result.diagnostic = "cannot fork curl process";
        return result;
    }
    if (child == 0) {
        ::dup2(input_pipe[0], STDIN_FILENO);
        ::dup2(output_pipe[1], STDOUT_FILENO);
        ::dup2(output_pipe[1], STDERR_FILENO);
        for (const int fd : {input_pipe[0], input_pipe[1], output_pipe[0], output_pipe[1]}) ::close(fd);
        ::execlp("curl", "curl", "-q", "--config", "-", static_cast<char*>(nullptr));
        _exit(127);
    }

    result.launched = true;
    ::close(input_pipe[0]);
    ::close(output_pipe[1]);
    const std::string config = make_curl_config(url, api_key, files, !request_body.empty());

    if (!write_all(input_pipe[1], config)) {
        ::close(input_pipe[1]);
        ::kill(child, SIGTERM);
        ::waitpid(child, nullptr, 0);
        ::close(output_pipe[0]);
        result.diagnostic = "cannot send configuration to curl";
        return result;
    }
    ::close(input_pipe[1]);
    result.diagnostic = trim_ascii(read_pipe(output_pipe[0]));
    ::close(output_pipe[0]);

    int status = 0;
    if (::waitpid(child, &status, 0) < 0) {
        result.diagnostic = "cannot wait for curl process";
        return result;
    }
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    result.http_status = trailing_http_status(result.diagnostic);

    std::ifstream response(files.response_path, std::ios::binary);
    if (response) {
        result.body.assign(std::istreambuf_iterator<char>(response),
                           std::istreambuf_iterator<char>());
    }
    return result;
}
#endif

} // namespace

namespace chat {

std::optional<std::string> fetch_assistant_source(std::string_view url) {
    constexpr int max_attempts = 2;
    const auto host = url.substr(8, url.find('/', 8) - 8);
    for (int attempt = 1; attempt <= max_attempts; ++attempt) {
        CurlResult response = run_curl(url, {}, {});
        const auto status = response.http_status.value_or(0);
        if (response.exit_code == 0 && status == 200 &&
            !response.body.empty() && response.body.size() <= 524288) {
            return std::move(response.body);
        }
        std::cerr << "[Assistant source] " << host << " attempt=" << attempt
                  << " curl=" << response.exit_code << " http=" << status
                  << " bytes=" << response.body.size() << '\n';
        const auto code = response.exit_code;
        const bool transient = response.timed_out || status == 408 || status == 429 ||
            (status >= 500 && status < 600) ||
            (response.launched && (code == 5 || code == 6 || code == 7 || code == 18 ||
                                   code == 28 || code == 35 || code == 52 || code == 55 || code == 56));
        if (!transient || attempt == max_attempts) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return std::nullopt;
}

std::string load_deepseek_api_key(const std::filesystem::path& path) {
    // 1. 优先读取系统环境变量 DEEPSEEK_API_KEY
    if (const char* env_key = std::getenv("DEEPSEEK_API_KEY")) {
        std::string key = trim_ascii(env_key);
        if (key.starts_with("sk-") && key.size() > 3) {
            return key;
        }
    }

    // 2. 读取配置文件 data/config.json
    try {
        std::error_code ec;
        if (std::filesystem::exists("data/config.json", ec)) {
            std::ifstream cfg_file("data/config.json");
            if (cfg_file.is_open()) {
                json cfg;
                cfg_file >> cfg;
                if (cfg.contains("ai_api_key") && cfg["ai_api_key"].is_string()) {
                    std::string key = trim_ascii(cfg["ai_api_key"].get<std::string>());
                    if (key.starts_with("sk-") && key.size() > 3) {
                        return key;
                    }
                }
            }
        }
    } catch (...) {
    }

    // 3. 兜底读取本地文件
    std::ifstream input(path);
    std::string key;
    if (!input || !std::getline(input, key)) {
        return {};
    }
    key = trim_ascii(std::move(key));
    if (!key.starts_with("sk-") || key.size() <= 3) {
        return {};
    }
    return key;
}

static AiCompletionResult request_completion(std::string_view endpoint, const std::string& api_key,
                                             const json& request) {
    const CurlResult curl = run_curl(endpoint, api_key, request.dump());
    if (!curl.launched) {
        return {false, {}, curl.diagnostic};
    }
    if (curl.timed_out) {
        return {false, {}, "Model request timed out"};
    }
    if (curl.exit_code != 0) {
        return {false, {}, "curl failed: " + curl.diagnostic};
    }
    if (!curl.http_status || *curl.http_status != 200) {
        const std::string status = curl.http_status
                                       ? std::to_string(*curl.http_status)
                                       : "unknown";
        return {false, {}, "Model returned HTTP " + status};
    }

    try {
        const json response = json::parse(curl.body);
        const auto choices = response.find("choices");
        if (choices == response.end() || !choices->is_array() ||
            choices->empty()) {
            return {false, {}, "Model response has no choices"};
        }
        const auto message = choices->at(0).find("message");
        if (message == choices->at(0).end() || !message->is_object()) {
            return {false, {}, "Model response has no message"};
        }
        const auto content = message->find("content");
        if (content == message->end() || !content->is_string()) {
            return {false, {}, "Model response has no text content"};
        }
        std::string reply = trim_ascii(content->get<std::string>());
        if (reply.empty()) {
            return {false, {}, "Model returned an empty response"};
        }
        return {true, std::move(reply), {}};
    } catch (const json::exception& error) {
        return {false, {}, std::string{"cannot parse Model response: "} +
                               error.what()};
    }
}

AiCompletionResult request_deepseek_completion(const std::string& api_key, const json& messages) {
    if (api_key.empty()) return {false, {}, "DeepSeek API key is not configured"};
    return request_completion("https://api.deepseek.com/chat/completions", api_key, {
        {"model", "deepseek-flash"}, {"messages", messages}, {"thinking", {{"type", "disabled"}}},
        {"max_tokens", 1800}, {"stream", false}
    });
}

AiCompletionResult request_agent_completion(std::string_view endpoint, const std::string& model,
                                            const std::string& reasoning_effort, const json& messages) {
    json request{
        {"model", model}, {"messages", messages}, {"max_tokens", 1000}, {"temperature", 0},
        {"stream", false}
    };
    if (!reasoning_effort.empty()) request["reasoning_effort"] = reasoning_effort;
    return request_completion(endpoint, "", request);
}

} // namespace chat
