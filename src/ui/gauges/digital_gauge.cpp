#include "digital_gauge.h"
#include "data/channel.h"

#include <format>

namespace ui
{

const int labelSize = 30;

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
        int fontSize = static_cast<int>(mSize.y * 0.9f);
        int lblSize = std::min(labelSize, fontSize);
        int valueY = mPosition.y + (mSize.y - fontSize) / 2;
        int labelY = mPosition.y + (mSize.y - lblSize) / 2;

        if (auto str = formatter_(mChannel))
        {
            auto cstr = str.value().c_str();
            int valueWidth = MeasureText(cstr, fontSize);
            int nameWidth = MeasureText(name.c_str(), lblSize);
            int padding = lblSize / 3;
            int gap = lblSize / 2;
            int remainingStart = mPosition.x + padding + nameWidth + gap;
            int remainingWidth = mSize.x - padding - nameWidth - gap;
            int valueX = remainingStart + (remainingWidth - valueWidth) / 2;
            DrawText(name.c_str(), mPosition.x + padding, labelY, lblSize, LIGHTGRAY);
            DrawText(cstr, valueX, valueY, fontSize, WHITE);
        }
        else
        {
            int padding = lblSize / 3;
            DrawText(name.c_str(), mPosition.x + padding, labelY, lblSize, LIGHTGRAY);
            // red X of doom
            DrawLineEx(mPosition, {mPosition.x + mSize.x, mPosition.y + mSize.y}, 3, RED);
            DrawLineEx({mPosition.x, mPosition.y + mSize.y}, {mPosition.x + mSize.x, mPosition.y}, 3, RED);
        }
    }
    else
    {
        // Normal layout: value on top, label at bottom
        int ySpace = mSize.y - labelSize;
        int fontSize = static_cast<int>(ySpace * 0.9f);

        int nameWidth = MeasureText(name.c_str(), labelSize);
        DrawText(name.c_str(),
                 static_cast<int>(center.x) - nameWidth / 2,
                 mPosition.y + mSize.y - labelSize,
                 labelSize,
                 WHITE);

        if (auto str = formatter_(mChannel))
        {
            auto cstr = str.value().c_str();
            int textWidth = MeasureText(cstr, fontSize);
            DrawText(cstr, static_cast<int>(center.x) - textWidth / 2, mPosition.y + ySpace / 20, fontSize, WHITE);
        }
        else
        {
            // red X of doom
            DrawLineEx(mPosition, {mPosition.x + mSize.x, mPosition.y + mSize.y - labelSize}, 3, RED);
            DrawLineEx({mPosition.x, mPosition.y + mSize.y - labelSize}, {mPosition.x + mSize.x, mPosition.y}, 3, RED);
        }
    }

    // EndScissorMode();
}
} // namespace ui
