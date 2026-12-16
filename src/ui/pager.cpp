#include "pager.h"

#include "gauges/channel_table.h"
#include "gauges/status_panel.h"

#include <cmath>
#include <iostream>
#include <memory>

namespace ui
{

Pager::Pager(const nlohmann::json& pagesJson,
             const nlohmann::json& pagerConfig,
             const data::ChannelProvider& channels,
             const annunciator::Annunciator* annunciator,
             const std::vector<lap_timer::LapTimer*>& lapTimers,
             const std::filesystem::path& logDir)
{
    pages_.reserve(pagesJson.size() + 2);

    for (const auto& pageJson : pagesJson)
    {
        pages_.emplace_back(pageJson, channels, annunciator, lapTimers);
    }

    // Status page, always appended: how to reach the dash, and the log disk's free space.
    {
        const PageDimensions dims{};

        Page statusPage(nlohmann::json::object(), channels, dims, annunciator);
        statusPage.add(std::make_unique<StatusPanel>(logDir, Vector2{0.0f, 0.0f}, Vector2{dims.width, dims.height}));

        pages_.push_back(std::move(statusPage));
    }

    // Debug page, always appended after the configured ones: every channel in the system
    // with its own units and precision, filling the whole page.
    {
        const PageDimensions dims{};

        Page debugPage(nlohmann::json::object(), channels, dims, annunciator);
        debugPage.add(std::make_unique<ChannelTable>(channels, Vector2{0.0f, 0.0f}, Vector2{dims.width, dims.height}));

        pages_.push_back(std::move(debugPage));
    }

    if (pagerConfig.empty())
    {
        return;
    }

    std::string mode = pagerConfig.at("mode").get<std::string>();
    if (mode == "selector")
    {
        std::string channelName = pagerConfig.at("channel").get<std::string>();
        selectorChannel_ = channels.getChannel(channelName);
        if (!selectorChannel_)
        {
            std::cerr << "pager: selector channel not found: " << channelName << "\n";
        }
    }
    else if (mode == "next_prev")
    {
        std::string nextName = pagerConfig.at("next").get<std::string>();
        std::string prevName = pagerConfig.at("prev").get<std::string>();
        nextChannel_ = channels.getChannel(nextName);
        prevChannel_ = channels.getChannel(prevName);
        wrap_ = pagerConfig.value("wrap", true);

        if (!nextChannel_)
        {
            std::cerr << "pager: next channel not found: " << nextName << "\n";
        }
        if (!prevChannel_)
        {
            std::cerr << "pager: prev channel not found: " << prevName << "\n";
        }
    }
    else
    {
        std::cerr << "pager: unknown mode: " << mode << "\n";
    }
}

void Pager::update()
{
    if (pages_.empty())
    {
        return;
    }

    if (selectorChannel_)
    {
        auto val = selectorChannel_->get();
        if (val.has_value())
        {
            long index = std::lround(val.value());
            if (index < 0)
            {
                index = 0;
            }
            if (static_cast<size_t>(index) >= pages_.size())
            {
                index = static_cast<long>(pages_.size() - 1);
            }
            currentPage_ = static_cast<size_t>(index);
        }
    }
    else if (nextChannel_ || prevChannel_)
    {
        if (nextChannel_)
        {
            auto val = nextChannel_->get();
            bool active = val.has_value() && val.value() > 0;
            if (active && !nextWasActive_)
            {
                move(1);
            }
            nextWasActive_ = active;
        }

        if (prevChannel_)
        {
            auto val = prevChannel_->get();
            bool active = val.has_value() && val.value() > 0;
            if (active && !prevWasActive_)
            {
                move(-1);
            }
            prevWasActive_ = active;
        }
    }
}

void Pager::draw()
{
    if (!pages_.empty())
    {
        pages_[currentPage_].draw();
    }
}

void Pager::move(int direction)
{
    if (pages_.empty())
    {
        return;
    }

    if (direction > 0)
    {
        if (wrap_)
        {
            currentPage_ = (currentPage_ + 1) % pages_.size();
        }
        else if (currentPage_ + 1 < pages_.size())
        {
            currentPage_++;
        }
    }
    else if (direction < 0)
    {
        if (currentPage_ == 0)
        {
            if (wrap_)
            {
                currentPage_ = pages_.size() - 1;
            }
        }
        else
        {
            currentPage_--;
        }
    }
}

} // namespace ui
