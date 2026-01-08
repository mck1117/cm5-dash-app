#pragma once

#include <nlohmann/json.hpp>

#include <vector>

#include "data/channel_manager.h"
#include "page.h"

namespace ui {

class Pager {
public:
    Pager(const nlohmann::json& j, const data::ChannelProvider& channels);

    Pager(const Pager&) = delete;
    Pager& operator=(const Pager&) = delete;
    Pager(Pager&&) = delete;
    Pager& operator=(Pager&&) = delete;

    void draw();
    void move(int direction);

private:
    std::vector<Page> pages_;
    size_t currentPage_{0};
};

} // namespace ui
