#include "qr.h"

#include <qrcodegen.hpp>

#include <algorithm>
#include <cmath>
#include <exception>

namespace ui::qr
{

std::optional<Matrix> encode(const std::string& text)
{
    try
    {
        const auto code = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);

        Matrix matrix;
        matrix.size = code.getSize();
        matrix.dark.reserve(static_cast<size_t>(matrix.size * matrix.size));
        for (int y = 0; y < matrix.size; y++)
        {
            for (int x = 0; x < matrix.size; x++)
            {
                matrix.dark.push_back(code.getModule(x, y));
            }
        }
        return matrix;
    }
    catch (const std::exception&) // qrcodegen::data_too_long
    {
        return std::nullopt;
    }
}

Rectangle draw(const Matrix& matrix, Rectangle area)
{
    const int modules = matrix.size + 2 * kQuietZone;
    const float side = std::min(area.width, area.height);
    const int modulePx = static_cast<int>(std::floor(side / static_cast<float>(modules)));
    if (matrix.size == 0 || modulePx < 1)
    {
        return {area.x, area.y, 0.0f, 0.0f};
    }

    const int px = modules * modulePx;
    const int left = static_cast<int>(area.x + (area.width - static_cast<float>(px)) / 2.0f);
    const int top = static_cast<int>(area.y + (area.height - static_cast<float>(px)) / 2.0f);

    DrawRectangle(left, top, px, px, WHITE);

    // One rectangle per run of dark modules along a row rather than one per module: a Wi-Fi code
    // is ~33x33, a few hundred quads instead of a thousand-odd
    const int originX = left + kQuietZone * modulePx;
    const int originY = top + kQuietZone * modulePx;
    for (int y = 0; y < matrix.size; y++)
    {
        int x = 0;
        while (x < matrix.size)
        {
            if (!matrix.at(x, y))
            {
                x++;
                continue;
            }
            const int start = x;
            while (x < matrix.size && matrix.at(x, y))
            {
                x++;
            }
            DrawRectangle(originX + start * modulePx, originY + y * modulePx, (x - start) * modulePx, modulePx, BLACK);
        }
    }

    return {static_cast<float>(left), static_cast<float>(top), static_cast<float>(px), static_cast<float>(px)};
}

} // namespace ui::qr
