#pragma once

#include <nlohmann/json.hpp>

#include <memory>
#include <vector>

#include "data/channel_manager.h"
#include "page.h"

namespace ui {

class Pager {
public:
    Pager(const nlohmann::json& j, const data::ChannelProviderBase& channels);

    void draw();
    void move(int direction);

private:
    std::vector<std::unique_ptr<Page>> pages_;
    size_t currentPage_{0};
};

} // namespace ui
