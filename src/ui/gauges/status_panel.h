#pragma once

#include "sysinfo/system_status.h"
#include "ui/drawable.h"

#include <raylib.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace logging
{
class Logger;
}

namespace ui
{

// One row of the status page: a label, then either text or (when `fraction` is set) a bar.
struct StatusLine
{
    std::string label;
    std::string value;
    Color color = WHITE;
    std::optional<float> fraction; // 0..1, drawn as a bar after `value`
};

// What the status page says for a snapshot, top to bottom. Pure, so it's testable without a
// window or a network.
std::vector<StatusLine> statusLines(const sysinfo::SystemStatus& status);

// The status page: how to reach the dash (Wi-Fi access point, hostname, every address) and how
// much room the logs have and how fast they're filling it, for someone who'd otherwise need a
// shell to find out. Re-reads the system once a second, and only while drawn, like
// HistoryGraph's sampling. `logger` is null when the config doesn't log.
class StatusPanel : public Drawable
{
public:
    StatusPanel(const logging::Logger* logger,
                Vector2 position,
                Vector2 size,
                std::filesystem::path accessPointFile = sysinfo::kAccessPointFile);

    void draw() const override;

private:
    void drawLine(const StatusLine& line, Rectangle row, float labelWidth, float fontSize) const;

    const logging::Logger* const logger_;
    const std::filesystem::path accessPointFile_;
    const Vector2 position_;
    const Vector2 size_;

    mutable std::vector<StatusLine> lines_;
    mutable std::optional<std::chrono::steady_clock::time_point> refreshedAt_;
};

} // namespace ui
