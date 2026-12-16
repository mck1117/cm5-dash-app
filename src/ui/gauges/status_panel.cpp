#include "status_panel.h"

#include "log/logger.h"
#include "ui/text.h"

#include <algorithm>
#include <format>

namespace
{

constexpr auto kRefreshInterval = std::chrono::seconds(1);

constexpr float kMaxFontSize = 44.0f;
constexpr float kLineSpacing = 1.5f; // row height, in font sizes

// Above this much of the log disk used, the disk line turns yellow, then red.
constexpr float kDiskWarnFraction = 0.8f;
constexpr float kDiskCriticalFraction = 0.95f;

constexpr Color kBarBackground = {48, 48, 48, 255};

} // anonymous namespace

namespace ui
{

std::vector<StatusLine> statusLines(const sysinfo::SystemStatus& status)
{
    std::vector<StatusLine> lines;

    if (status.accessPoint)
    {
        lines.push_back({"Wi-Fi", status.accessPoint->ssid, SKYBLUE, std::nullopt});
        lines.push_back(
            {"Password", status.accessPoint->psk.empty() ? "(none)" : status.accessPoint->psk, SKYBLUE, std::nullopt});
    }
    else
    {
        lines.push_back({"Wi-Fi", "no access point", GRAY, std::nullopt});
    }

    if (status.hostname.empty())
    {
        lines.push_back({"Hostname", "unknown", GRAY, std::nullopt});
    }
    else
    {
        // .local: avahi in the OS image answers mDNS for it, so it works without knowing the IP.
        lines.push_back(
            {"Hostname", std::format("{}  /  {}.local", status.hostname, status.hostname), WHITE, std::nullopt});
    }

    if (status.addresses.empty())
    {
        lines.push_back({"Network", "no addresses", GRAY, std::nullopt});
    }
    for (const auto& address : status.addresses)
    {
        lines.push_back({address.name, address.address, WHITE, std::nullopt});
    }

    if (!status.logDisk)
    {
        lines.push_back({"Log disk", "not logging", GRAY, std::nullopt});
    }
    else
    {
        const auto& disk = *status.logDisk;
        const float used =
            disk.totalBytes == 0
                ? 0.0f
                : static_cast<float>(static_cast<double>(disk.usedBytes()) / static_cast<double>(disk.totalBytes));

        const Color color = used >= kDiskCriticalFraction ? RED : used >= kDiskWarnFraction ? YELLOW : WHITE;

        lines.push_back({"Log disk",
                         std::format("{} free of {}",
                                     sysinfo::formatBytes(disk.availableBytes),
                                     sysinfo::formatBytes(disk.totalBytes)),
                         color,
                         used});

        if (status.logBytesPerSecond && *status.logBytesPerSecond > 0.0)
        {
            const double rate = *status.logBytesPerSecond;
            lines.push_back({"Log rate",
                             std::format("{}/s, {}/h: full in {}",
                                         sysinfo::formatBytes(static_cast<std::uint64_t>(rate)),
                                         sysinfo::formatBytes(static_cast<std::uint64_t>(rate * 3600.0)),
                                         sysinfo::formatDuration(static_cast<double>(disk.availableBytes) / rate)),
                             color,
                             std::nullopt});
        }

        lines.push_back({"Logging to", disk.path.string(), GRAY, std::nullopt});
    }

    return lines;
}

StatusPanel::StatusPanel(const logging::Logger* logger,
                         Vector2 position,
                         Vector2 size,
                         std::filesystem::path accessPointFile)
    : logger_(logger)
    , accessPointFile_(std::move(accessPointFile))
    , position_(position)
    , size_(size)
{
}

void StatusPanel::draw() const
{
    const auto now = std::chrono::steady_clock::now();
    if (!refreshedAt_ || now - *refreshedAt_ >= kRefreshInterval)
    {
        auto status = sysinfo::capture(logger_ ? logger_->logDir() : std::filesystem::path{}, accessPointFile_);
        if (logger_)
        {
            status.logBytesPerSecond = logger_->estimatedBytesPerSecond();
        }
        lines_ = statusLines(status);
        refreshedAt_ = now;
    }

    if (lines_.empty() || size_.x <= 0.0f || size_.y <= 0.0f)
    {
        return;
    }

    const float rowHeight = std::min(size_.y / static_cast<float>(lines_.size()), kMaxFontSize * kLineSpacing);
    const float fontSize = rowHeight / kLineSpacing;

    float labelWidth = 0.0f;
    for (const auto& line : lines_)
    {
        labelWidth = std::max(labelWidth, ui::text::measure(line.label.c_str(), fontSize));
    }

    for (size_t i = 0; i < lines_.size(); i++)
    {
        const Rectangle row = {position_.x, position_.y + static_cast<float>(i) * rowHeight, size_.x, rowHeight};
        drawLine(lines_[i], row, labelWidth, fontSize);
    }
}

void StatusPanel::drawLine(const StatusLine& line, Rectangle row, float labelWidth, float fontSize) const
{
    const float padding = fontSize;
    const float valueX = row.x + padding + labelWidth + padding;
    const float available = row.x + row.width - padding - valueX;
    if (available <= 0.0f)
    {
        return;
    }

    const float y = row.y + (row.height - fontSize) / 2.0f;
    ui::text::draw(line.label.c_str(), {row.x + padding, y}, fontSize, LIGHTGRAY);

    // The bar, when there is one, takes what the text leaves, but never less than a third.
    const float textWidth = ui::text::measure(line.value.c_str(), fontSize);
    const float barWidth = line.fraction ? std::max(available - textWidth - padding, available / 3.0f) : 0.0f;
    const float textRoom = line.fraction ? available - barWidth - padding : available;

    // Shrink rather than clip: a truncated address or password is worse than a small one.
    const float size = textWidth > textRoom ? fontSize * textRoom / textWidth : fontSize;
    ui::text::draw(line.value.c_str(), {valueX, row.y + (row.height - size) / 2.0f}, size, line.color);

    if (line.fraction)
    {
        const Rectangle bar = {row.x + row.width - padding - barWidth, y, barWidth, fontSize};
        DrawRectangleRec(bar, kBarBackground);
        DrawRectangleRec({bar.x, bar.y, bar.width * std::clamp(*line.fraction, 0.0f, 1.0f), bar.height}, line.color);
    }
}

} // namespace ui
