#pragma once

#include "channel.h"

#include <algorithm>
#include <string>

namespace data {

struct ChannelProvider {
    virtual Channel* getChannel(const std::string& name) const = 0;

    virtual ~ChannelProvider() = default;
};

class ChannelProviderBase : public ChannelProvider {
public:
    virtual ~ChannelProviderBase() = default;

    Channel* getChannel(const std::string& name) const override {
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

class ChannelManager : public ChannelProvider {
public:
    void add(std::unique_ptr<ChannelProvider> provider) {
        providers_.push_back(std::move(provider));
    }

    Channel* getChannel(const std::string& name) const override {
        for (const auto& provider : providers_) {
            Channel* channel = provider->getChannel(name);
            if (channel != nullptr) {
                return channel;
            }
        }

        return nullptr;
    }

private:
    std::vector<std::unique_ptr<ChannelProvider>> providers_;
};

} // namespace data
