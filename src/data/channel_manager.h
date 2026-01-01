#pragma once

#include "channel.h"

#include <algorithm>
#include <string>

namespace data {

class ChannelProviderBase {
public:
    virtual ~ChannelProviderBase() = default;

    const Channel* getChannel(const std::string& name) const {
        auto it = std::find_if(channels_.begin(), channels_.end(),
            [&name](const std::unique_ptr<Channel>& ch) { return ch->name() == name; });

        if (it != channels_.end()) {
            return it->get();
        }

        return nullptr;
    }

protected:
    std::vector<std::unique_ptr<Channel>> channels_;
};

class ChannelManager {
public:
    void addProvider(std::unique_ptr<ChannelProviderBase> provider) {
        providers_.push_back(std::move(provider));
    }

private:
    std::vector<std::unique_ptr<ChannelProviderBase>> providers_;
};

} // namespace data
