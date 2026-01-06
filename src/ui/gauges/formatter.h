#pragma once

#include <functional>
#include <optional>
#include <string>

namespace data
{
class Channel;
}

namespace ui
{
using Formatter = std::function<std::optional<std::string>(const data::Channel&)>;
}
