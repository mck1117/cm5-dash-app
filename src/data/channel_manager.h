#pragma once

#include "channel.h"

#include <algorithm>
#include <string>
#include <vector>

namespace data
{

struct ChannelProvider
{
    virtual Channel* getChannel(const std::string& name) const = 0;
    virtual std::vector<Channel*> getChannels() const = 0;

    virtual ~ChannelProvider() = default;
};

class ChannelProviderBase : public ChannelProvider
{
public:
    virtual ~ChannelProviderBase() = default;

    Channel* getChannel(const std::string& name) const override
    {
        auto it = std::find_if(channels_.begin(),
                               channels_.end(),
                               [&name](const std::unique_ptr<Channel>& ch) { return ch->name() == name; });

        if (it != channels_.end())
        {
            return it->get();
        }

        return nullptr;
    }

    std::vector<Channel*> getChannels() const override
    {
        std::vector<Channel*> result;

        std::transform(channels_.begin(),
                       channels_.end(),
                       std::back_inserter(result),
                       [](const std::unique_ptr<Channel>& ch) { return ch.get(); });

        return result;
    }

protected:
    std::vector<std::unique_ptr<Channel>> channels_;
};

class ChannelManager : public ChannelProvider
{
public:
    void add(std::unique_ptr<ChannelProvider> provider) { providers_.push_back(std::move(provider)); }

    Channel* getChannel(const std::string& name) const override
    {
        for (const auto& provider : providers_)
        {
            Channel* channel = provider->getChannel(name);
            if (channel != nullptr)
            {
                return channel;
            }
        }

        return nullptr;
    }

    std::vector<Channel*> getChannels() const override
    {
        std::vector<Channel*> result;

        {
            size_t totalSize = 0;

            for (const auto& provider : providers_)
            {
                totalSize += provider->getChannels().size();
            }

            result.reserve(totalSize);
        }

        for (const auto& provider : providers_)
        {
            const auto providerChannels = provider->getChannels();
            result.insert(result.end(), providerChannels.begin(), providerChannels.end());
        }

        return result;
    }

private:
    std::vector<std::unique_ptr<ChannelProvider>> providers_;
};

} // namespace data
