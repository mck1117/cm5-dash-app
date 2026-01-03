#include "pager.h"

namespace ui
{

Pager::Pager(const nlohmann::json& j, const data::ChannelProviderBase& channels)
{
    for (const auto& pageJson : j)
    {
        pages_.push_back(std::make_unique<Page>(pageJson, channels));
    }
}

void Pager::draw()
{
    if (!pages_.empty())
    {
        pages_[currentPage_]->draw();
    }
}

void Pager::move(int direction)
{
    if (pages_.empty()) {
        return;
    }

    if (direction > 0) {
        currentPage_ = (currentPage_ + 1) % pages_.size();
    } else if (direction < 0) {
        if (currentPage_ == 0) {
            currentPage_ = pages_.size() - 1;
        } else {
            currentPage_--;
        }
    }
}

}
