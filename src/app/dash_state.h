#pragma once

#include "annunciator/annunciator.h"
#include "data/channel_manager.h"
#include "log/logger.h"
#include "log/racecapture_uploader.h"
#include "net/channel_publisher.h"
#include "ui/pager.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace data
{
class BuiltinChannels;
class RolloverAccumulator;
} // namespace data

namespace io
{
class CsvChannelProvider;
}

namespace lap_timer
{
class LapTimer;
}

namespace net
{
class NetworkChannelProvider;
}

namespace app
{

// Everything reload() in main.cpp used to own directly, minus SecondaryViewport: that needs a
// live window and the pipe-fd hand-off across reloads (see releasePipe() at the main.cpp call
// site), so it stays owned by main.cpp itself.
struct DashState
{
    std::unique_ptr<data::ChannelManager> channelManager;
    std::optional<ui::Pager> pager;
    std::optional<logging::Logger> logger;
    std::optional<logging::RaceCaptureUploader> rcUploader;
    std::optional<net::ChannelPublisher> publisher;
    std::unique_ptr<annunciator::Annunciator> annunciatorSystem;

    // Non-owning, into channelManager -- kept so the main loop can drive their per-frame
    // update() without walking the channel manager to find them again.
    data::BuiltinChannels* builtinChannels = nullptr;
    io::CsvChannelProvider* csvProvider = nullptr;

    // Non-owning, into channelManager. Kept so the main loop can watch epochChanged() and
    // rebuild when the publisher's channel list changes underneath us.
    net::NetworkChannelProvider* netProvider = nullptr;

    // One per entry in the "lap_timer" config section, in config orders
    std::vector<lap_timer::LapTimer*> lapTimers;

    // One per entry in the "accumulators" config section, in config order
    std::vector<data::RolloverAccumulator*> accumulators;
};

// Builds a full DashState from an already-parsed config. Touches no globals and leaves
// whatever it was given untouched on failure -- it only ever constructs a new, independent
// state.
//
// Config should already have passed validate() (see config_validate.h), but that only rules
// out the specific keys the builder assumes exist; a provider constructor can still throw for
// reasons validate() can't see (a CAN interface that doesn't exist, a track file it can't
// read, ...). Callers should catch and fall back to a previous good config.
std::unique_ptr<DashState> buildDashState(const nlohmann::json& config);

} // namespace app
