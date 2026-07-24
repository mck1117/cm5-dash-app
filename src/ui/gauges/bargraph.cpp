#include "bargraph.h"
#include "data/channel.h"
#include "ui/text.h"

#include <format>

namespace ui
{

void Bargraph::draw() const
{
    float fontSize = mSize.y * 0.8f;

    auto val = mChannel.get();
    if (val)
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(mChannel.digits()) << val.value();
        std::string str = ss.str();

        float clampedVal = std::clamp<float>(val.value(), min_, max_);
        float graphWidth = (clampedVal - min_) / (max_ - min_) * mSize.x;

        // Draw bargraph background
        DrawRectangle(mPosition.x, mPosition.y, graphWidth, mSize.y, GREEN);

        // Render text value in front of bargraph
        ui::text::draw(
            str.c_str(), {mPosition.x + fontSize / 4, mPosition.y + mSize.y / 2 - fontSize / 2}, fontSize, WHITE);
    }
    else
    {
        // red X of doom
        DrawLineEx(mPosition, {mPosition.x + mSize.x, mPosition.y + mSize.y}, 5, RED);
        DrawLineEx({mPosition.x, mPosition.y + mSize.y}, {mPosition.x + mSize.x, mPosition.y}, 5, RED);
    }
}

} // namespace ui
