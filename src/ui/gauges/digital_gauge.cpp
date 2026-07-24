#include "digital_gauge.h"
#include "data/channel.h"
#include "ui/text.h"

#include <format>

namespace ui
{

const int labelSize = 40;

void DigitalGauge::draw() const
{
    // Clip any rendering to the gauge bounds
    // BeginScissorMode(mPosition.x, mPosition.y, mSize.x, mSize.y);

    DrawRectangle(mPosition.x, mPosition.y, mSize.x, mSize.y, DARKGRAY);

    Vector2 center = {
        mPosition.x + mSize.x / 2,
        mPosition.y + mSize.y / 2,
    };

    const auto& name = label_.value_or(mChannel.name());
    bool inlineLbl = labelSize > mSize.y / 2;

    if (inlineLbl)
    {
        // Short gauge: render value and label side by side
        int fontSize = static_cast<int>(mSize.y * 0.98f);
        int lblSize = std::min(labelSize, fontSize);
        int valueY = mPosition.y + (mSize.y - fontSize) / 2;
        int labelY = mPosition.y + (mSize.y - lblSize) / 2;

        if (auto str = formatter_(mChannel))
        {
            auto cstr = str.value().c_str();
            int valueWidth = static_cast<int>(ui::text::measure(cstr, static_cast<float>(fontSize)));
            int nameWidth = static_cast<int>(ui::text::measure(name.c_str(), static_cast<float>(lblSize)));
            int padding = lblSize / 3;
            int gap = lblSize / 2;
            int remainingStart = mPosition.x + padding + nameWidth + gap;
            int remainingWidth = mSize.x - padding - nameWidth - gap;
            int valueX = remainingStart + (remainingWidth - valueWidth) / 2;
            ui::text::draw(name.c_str(),
                           {mPosition.x + padding, static_cast<float>(labelY)},
                           static_cast<float>(lblSize),
                           LIGHTGRAY);
            ui::text::draw(
                cstr, {static_cast<float>(valueX), static_cast<float>(valueY)}, static_cast<float>(fontSize), WHITE);
        }
        else
        {
            int padding = lblSize / 3;
            ui::text::draw(name.c_str(),
                           {mPosition.x + padding, static_cast<float>(labelY)},
                           static_cast<float>(lblSize),
                           LIGHTGRAY);
            // red X of doom
            DrawLineEx(mPosition, {mPosition.x + mSize.x, mPosition.y + mSize.y}, 5, RED);
            DrawLineEx({mPosition.x, mPosition.y + mSize.y}, {mPosition.x + mSize.x, mPosition.y}, 5, RED);
        }
    }
    else
    {
        // Normal layout: value on top, label at bottom
        int ySpace = mSize.y - labelSize;
        int fontSize = static_cast<int>(ySpace * 0.98f);

        int nameWidth = static_cast<int>(ui::text::measure(name.c_str(), static_cast<float>(labelSize)));
        ui::text::draw(
            name.c_str(),
            {static_cast<float>(static_cast<int>(center.x) - nameWidth / 2), mPosition.y + mSize.y - labelSize},
            static_cast<float>(labelSize),
            WHITE);

        if (auto str = formatter_(mChannel))
        {
            auto cstr = str.value().c_str();
            int textWidth = static_cast<int>(ui::text::measure(cstr, static_cast<float>(fontSize)));
            ui::text::draw(cstr,
                           {static_cast<float>(static_cast<int>(center.x) - textWidth / 2), mPosition.y + ySpace / 20},
                           static_cast<float>(fontSize),
                           WHITE);
        }
        else
        {
            // red X of doom
            DrawLineEx(mPosition, {mPosition.x + mSize.x, mPosition.y + mSize.y - labelSize}, 5, RED);
            DrawLineEx({mPosition.x, mPosition.y + mSize.y - labelSize}, {mPosition.x + mSize.x, mPosition.y}, 5, RED);
        }
    }

    // EndScissorMode();
}
} // namespace ui
