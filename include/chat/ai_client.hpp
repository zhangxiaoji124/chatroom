#pragma once

#include "chat/types.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace chat {

struct AiCompletionResult {
    bool ok = false;
    std::string reply;
    std::string diagnostic;
};

// Reads and validates the DeepSeek key without ever logging its value.
std::string load_deepseek_api_key(const std::filesystem::path& path);

// Calls DeepSeek through the system curl executable. The supplied messages
// must use the OpenAI-compatible {role, content} schema.
AiCompletionResult request_deepseek_completion(const std::string& api_key,
                                               const json& messages);
AiCompletionResult request_agent_completion(std::string_view endpoint, const std::string& model,
                                            const std::string& reasoning_effort, const json& messages);

// Callers build URLs from fixed HTTPS sources and encode user-supplied values.
std::optional<std::string> fetch_assistant_source(std::string_view url);

} // namespace chat
