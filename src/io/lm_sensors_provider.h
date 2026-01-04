#pragma once

#include <nlohmann/json.hpp>

#include "data/channel_manager.h"

namespace io {

class LmSensorsProvider final : public data::ChannelProviderBase {
public:
    LmSensorsProvider(const nlohmann::json& config);
};

} // namespace io
