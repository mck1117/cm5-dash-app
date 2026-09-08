#include "dash_state.h"

#include "annunciator/channel_annunciator_provider.h"
#include "data/builtin_channels.h"
#include "data/rollover_accumulator.h"
#include "io/can_channel_provider.h"
#include "io/csv_channel_provider.h"
#include "io/gpsd_channel_provider.h"
#include "io/lm_sensors_provider.h"
#include "laps/lap_timer.h"
#include "net/network_channel_provider.h"

#include <iostream>
#include <set>

namespace app
{

std::unique_ptr<DashState> buildDashState(const nlohmann::json& config)
{
    auto state = std::make_unique<DashState>();

    state->channelManager = std::make_unique<data::ChannelManager>();
    {
        auto builtins = std::make_unique<data::BuiltinChannels>();
        state->builtinChannels = builtins.get();
        state->channelManager->add(std::move(builtins));
    }

    const auto& providers = config.at("providers");
    for (const auto& providerConfig : providers.items())
    {
        if (providerConfig.key() == "can")
        {
            for (const auto& canConfig : providerConfig.value())
            {
                state->channelManager->add(std::make_unique<io::CanChannelProvider>(canConfig));
            }
        }
        else if (providerConfig.key() == "lm-sensors")
        {
            state->channelManager->add(std::make_unique<io::LmSensorsProvider>(providerConfig.value()));
        }
        else if (providerConfig.key() == "gpsd")
        {
            state->channelManager->add(std::make_unique<io::GpsdChannelProvider>(providerConfig.value()));
        }
        else if (providerConfig.key() == "csv")
        {
            const auto& csvConfig = providerConfig.value();
            std::string csvFile = csvConfig.at("file").get<std::string>();
            double skip = csvConfig.value("skip", 0.0);
            double rate = csvConfig.value("rate", 1.0);
            std::set<std::string> skipFields;
            if (csvConfig.contains("skipFields"))
            {
                for (const auto& field : csvConfig.at("skipFields"))
                {
                    skipFields.insert(field.get<std::string>());
                }
            }
            auto provider = std::make_unique<io::CsvChannelProvider>(csvFile, skip, rate, std::move(skipFields));
            state->csvProvider = provider.get();
            state->channelManager->add(std::move(provider));
        }
        else if (providerConfig.key() == "net")
        {
            auto provider =
                std::make_unique<net::NetworkChannelProvider>(net::parseProviderOptions(providerConfig.value()));
            state->netProvider = provider.get();
            state->channelManager->add(std::move(provider));
        }
        else
        {
            std::cerr << "Unknown provider type: " << providerConfig.key() << "\n";
        }
    }

    if (config.contains("lap_timer"))
    {
        for (auto& timer : lap_timer::makeLapTimers(config.at("lap_timer"), *state->channelManager))
        {
            state->lapTimers.push_back(timer.get());
            state->channelManager->add(std::move(timer));
        }
    }

    if (config.contains("accumulators"))
    {
        for (auto& accumulator : data::makeAccumulators(config.at("accumulators"), *state->channelManager))
        {
            state->accumulators.push_back(accumulator.get());
            state->channelManager->add(std::move(accumulator));
        }
    }

    if (config.contains("annunciator"))
    {
        const auto& annunciatorConfig = config.at("annunciator");

        state->annunciatorSystem = std::make_unique<annunciator::Annunciator>();
        state->annunciatorSystem->add(
            std::make_unique<annunciator::ChannelAnnunciatorProvider>(annunciatorConfig, *state->channelManager));

        if (annunciatorConfig.contains("ackChannel"))
        {
            std::string ackChannelName = annunciatorConfig.at("ackChannel").get<std::string>();
            data::Channel* ackChannel = state->channelManager->getChannel(ackChannelName);
            if (ackChannel)
            {
                state->annunciatorSystem->setAckChannel(ackChannel);
            }
            else
            {
                std::cerr << "annunciator: ack channel not found: " << ackChannelName << "\n";
            }
        }
    }

    if (config.contains("pages"))
    {
        state->pager.emplace(config.at("pages"),
                             config.value("pager", nlohmann::json::object()),
                             *state->channelManager,
                             state->annunciatorSystem.get(),
                             state->lapTimers);
    }

    if (config.contains("log"))
    {
        const auto& logConfig = config.at("log");
        auto logDir = logConfig.value("dir", "."); // default to working dir
        auto logRate = logConfig.value<double>("rate", 10);

        state->logger.emplace(*state->channelManager, logDir, logRate);
    }

    if (config.contains("racecapture"))
    {
        const auto& rcConfig = config.at("racecapture");
        auto rcHost = rcConfig.value("host", "telemetry.podium.live");
        int rcPort = rcConfig.value("port", 8080);
        auto rcDeviceId = rcConfig.at("deviceId").get<std::string>();
        double rcRate = rcConfig.value<double>("rate", 10);

        state->rcUploader.emplace(*state->channelManager, std::move(rcHost), rcPort, std::move(rcDeviceId), rcRate);
    }

    // Last, so the published channel list covers everything above -- lap timers and
    // accumulators included, not just the raw sources.
    if (config.contains("broadcast"))
    {
        state->publisher.emplace(*state->channelManager, net::parsePublisherOptions(config.at("broadcast")));
    }

    return state;
}

} // namespace app
