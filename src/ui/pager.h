#pragma once

#include <nlohmann/json.hpp>

#include <vector>

#include "data/channel_manager.h"
#include "page.h"

namespace annunciator
{
class Annunciator;
}

namespace lap_timer
{
class LapTimer;
}

namespace logging
{
class Logger;
}

namespace ui
{

class Pager
{
public:
    // After the configured pages come two more, always: the status page (StatusPanel, which
    // reports `logger`'s disk and write rate; null when the config doesn't log), then the
    // channel table debug page.
    Pager(const nlohmann::json& pagesJson,
          const nlohmann::json& pagerConfig,
          const data::ChannelProvider& channels,
          const annunciator::Annunciator* annunciator = nullptr,
          const std::vector<lap_timer::LapTimer*>& lapTimers = {},
          const logging::Logger* logger = nullptr);

    Pager(const Pager&) = delete;
    Pager& operator=(const Pager&) = delete;
    Pager(Pager&&) = delete;
    Pager& operator=(Pager&&) = delete;

    void update();
    void draw();
    void move(int direction);

    size_t currentPage() const { return currentPage_; }

    size_t pageCount() const { return pages_.size(); }

private:
    std::vector<Page> pages_;
    size_t currentPage_{0};

    data::Channel* selectorChannel_{nullptr};
    data::Channel* nextChannel_{nullptr};
    data::Channel* prevChannel_{nullptr};

    bool nextWasActive_{false};
    bool prevWasActive_{false};
    bool wrap_{true};
};

} // namespace ui
