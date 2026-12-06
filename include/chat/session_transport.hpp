#pragma once

#include <functional>
#include <string>

namespace chat {

enum class FrameRead { text, unsupported, closed };
using FrameReader = std::function<FrameRead(std::string&)>;
using FrameSender = std::function<bool(const std::string&)>;

} // namespace chat
