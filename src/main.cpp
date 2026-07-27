#include "annunciator/annunciator.h"
#include "annunciator/channel_annunciator_provider.h"
#include "data/builtin_channels.h"
#include "data/channel.h"
#include "io/can_channel_provider.h"
#include "io/csv_channel_provider.h"
#include "io/gpsd_channel_provider.h"
#include "io/lm_sensors_provider.h"
#include "laps/lap_timer.h"
#include "log/logger.h"
#include "log/racecapture_uploader.h"
#include "ui/pager.h"
#include "ui/secondary_viewport.h"
#include "ui/text.h"

#include <cstdlib>
#include <csignal>
#include <execinfo.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <set>
#include <nlohmann/json.hpp>
#include <raylib.h>

// Async-signal-safe crash handler
static void crashHandler(int sig)
{
    // signal name table - avoid non-signal-safe calls
    const char* name = "UNKNOWN";
    switch (sig)
    {
    case SIGSEGV: name = "SIGSEGV"; break;
    case SIGABRT: name = "SIGABRT"; break;
    case SIGFPE: name = "SIGFPE"; break;
    case SIGBUS: name = "SIGBUS"; break;
    case SIGILL: name = "SIGILL"; break;
    }

    const char prefix[] = "\nCaught signal: ";
    const char nl[] = "\n";

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-result"
    write(STDERR_FILENO, prefix, sizeof(prefix) - 1);
    write(STDERR_FILENO, name, __builtin_strlen(name));
    write(STDERR_FILENO, nl, 1);
#pragma GCC diagnostic pop

    constexpr int maxFrames = 64;
    void* frames[maxFrames];
    int count = backtrace(frames, maxFrames);

    const char header[] = "Stack trace:\n";
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-result"
    write(STDERR_FILENO, header, sizeof(header) - 1);
#pragma GCC diagnostic pop
    backtrace_symbols_fd(frames, count, STDERR_FILENO);

    // Re-raise with default handler to get proper exit code / core dump
    signal(sig, SIG_DFL);
    raise(sig);
}

static void installCrashHandler()
{
    struct sigaction sa{};
    sa.sa_handler = crashHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND; // one-shot to avoid infinite loops

    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGABRT, &sa, nullptr);
    sigaction(SIGFPE, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
    sigaction(SIGILL, &sa, nullptr);
}

static std::unique_ptr<data::ChannelManager> channelManager;
static std::optional<ui::Pager> pager;
static std::optional<ui::SecondaryViewport> secondaryViewport;
static data::BuiltinChannels* builtinChannels;
static io::CsvChannelProvider* csvProvider;
static std::optional<logging::Logger> logger;
static std::optional<logging::RaceCaptureUploader> rcUploader;
static lap_timer::LapTimer* lapTimer;
static std::unique_ptr<annunciator::Annunciator> annunciatorSystem;

namespace
{

struct ReloadResult
{
    std::filesystem::file_time_type configTime;
    nlohmann::json config;
};

ReloadResult reload(const std::string& configPath)
{
    secondaryViewport.reset();
    rcUploader.reset();
    logger.reset();
    pager.reset();
    annunciatorSystem.reset();
    channelManager.reset();
    builtinChannels = nullptr;
    csvProvider = nullptr;
    lapTimer = nullptr;

    channelManager = std::make_unique<data::ChannelManager>();
    {
        auto builtins = std::make_unique<data::BuiltinChannels>();
        builtinChannels = builtins.get();
        channelManager->add(std::move(builtins));
    }

    // read config file
    std::ifstream cfgFile(configPath);
    nlohmann::json config = nlohmann::json::parse(cfgFile);

    const auto& providers = config.at("providers");
    for (const auto& providerConfig : providers.items())
    {
        if (providerConfig.key() == "can")
        {
            for (const auto& canConfig : providerConfig.value())
            {
                channelManager->add(std::make_unique<io::CanChannelProvider>(canConfig));
            }
        }
        else if (providerConfig.key() == "lm-sensors")
        {
            channelManager->add(std::make_unique<io::LmSensorsProvider>(providerConfig.value()));
        }
        else if (providerConfig.key() == "gpsd")
        {
            channelManager->add(std::make_unique<io::GpsdChannelProvider>(providerConfig.value()));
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
            csvProvider = provider.get();
            channelManager->add(std::move(provider));
        }
        else
        {
            std::cerr << "Unknown provider type: " << providerConfig.key() << "\n";
        }
    }

    if (config.contains("lap_timer"))
    {
        auto timer = lap_timer::makeLapTimer(config.at("lap_timer"), *channelManager);
        if (timer)
        {
            lapTimer = timer.get();
            channelManager->add(std::move(timer));
        }
    }

    if (config.contains("annunciator"))
    {
        const auto& annunciatorConfig = config.at("annunciator");

        annunciatorSystem = std::make_unique<annunciator::Annunciator>();
        annunciatorSystem->add(
            std::make_unique<annunciator::ChannelAnnunciatorProvider>(annunciatorConfig, *channelManager));

        if (annunciatorConfig.contains("ackChannel"))
        {
            std::string ackChannelName = annunciatorConfig.at("ackChannel").get<std::string>();
            data::Channel* ackChannel = channelManager->getChannel(ackChannelName);
            if (ackChannel)
            {
                annunciatorSystem->setAckChannel(ackChannel);
            }
            else
            {
                std::cerr << "annunciator: ack channel not found: " << ackChannelName << "\n";
            }
        }
    }

    if (config.contains("pages"))
    {
        pager.emplace(config.at("pages"),
                      config.value("pager", nlohmann::json::object()),
                      *channelManager,
                      annunciatorSystem.get(),
                      lapTimer);
    }

    if (config.contains("log"))
    {
        const auto& logConfig = config.at("log");
        auto logDir = logConfig.value("dir", "."); // default to working dir
        auto logRate = logConfig.value<double>("rate", 10);

        logger.emplace(*channelManager, logDir, logRate);
    }

    if (config.contains("racecapture"))
    {
        const auto& rcConfig = config.at("racecapture");
        auto rcHost = rcConfig.value("host", "telemetry.podium.live");
        int rcPort = rcConfig.value("port", 8080);
        auto rcDeviceId = rcConfig.at("deviceId").get<std::string>();
        double rcRate = rcConfig.value<double>("rate", 10);

        rcUploader.emplace(*channelManager, std::move(rcHost), rcPort, std::move(rcDeviceId), rcRate);
    }

    return {std::filesystem::last_write_time(configPath), config};
}

void applyFontConfig(const nlohmann::json& config)
{
    std::string path = config.value<std::string>("font", ui::text::defaultPath());

    ui::text::load(path);
}
} // anonymous namespace

int main(int argc, char** argv)
{
    installCrashHandler();

    // Ignore SIGPIPE so that writing to a pipe whose read end has been closed
    // returns EPIPE from write() instead of killing the process.
    signal(SIGPIPE, SIG_IGN);

    std::string filename = argc >= 2 ? argv[1] : "../config.json";

    auto [lastConfigTime, lastConfig] = reload(filename);

    const bool headless = !lastConfig.contains("pages");

    unsigned int configFlags = FLAG_MSAA_4X_HINT;
    // In headless mode use the overlay dimensions so the EGL pbuffer matches.
    // In normal mode 0,0 selects native DRM resolution.
    int initW = 0;
    int initH = 0;

    if (headless)
    {
        configFlags |= FLAG_WINDOW_OFFSCREEN;

        if (lastConfig.contains("overlay"))
        {
            initW = lastConfig.at("overlay").value("width", 1280);
            initH = lastConfig.at("overlay").value("height", 720);
        }
    }

    SetConfigFlags(configFlags);
    InitWindow(initW, initH, "dash");
    applyFontConfig(lastConfig);

    bool rotateDisplay = false;
    int logicalW = GetScreenWidth();
    int logicalH = GetScreenHeight();

    Camera2D cam{};
    if (!headless)
    {
        int screenW = GetScreenWidth();
        int screenH = GetScreenHeight();
        rotateDisplay = screenH > screenW;

        // Logical space: always landscape (wider than tall)
        logicalW = rotateDisplay ? screenH : screenW;
        logicalH = rotateDisplay ? screenW : screenH;

        if (rotateDisplay)
        {
            cam.target = Vector2{logicalW / 2.0f, logicalH / 2.0f};
            cam.offset = Vector2{screenW / 2.0f, screenH / 2.0f};
            cam.rotation = 90.0f;
            cam.zoom = 1.0f;
        }
    }

    if (lastConfig.contains("overlay"))
    {
        secondaryViewport.emplace(lastConfig.at("overlay"), *channelManager, lapTimer);
    }

    while (!WindowShouldClose())
    {
        // Check if config file changed
        auto currentConfigTime = std::filesystem::last_write_time(filename);
        if (currentConfigTime != lastConfigTime)
        {
            std::cout << "Detected config file change, reloading..." << std::endl;

            // Release the pipe fd before reload() destroys the viewport so
            // ffmpeg's read end stays open across the config reload.
            int inheritedFd = -1;
            if (secondaryViewport)
            {
                inheritedFd = secondaryViewport->releasePipe();
            }

            auto [newTime, newConfig] = reload(filename);
            lastConfigTime = newTime;
            lastConfig = std::move(newConfig);

            applyFontConfig(lastConfig);

            if (lastConfig.contains("overlay"))
            {
                secondaryViewport.emplace(lastConfig.at("overlay"), *channelManager, lapTimer, inheritedFd);
                inheritedFd = -1; // ownership taken by new viewport
            }

            if (inheritedFd != -1)
            {
                close(inheritedFd); // overlay removed from config
            }
        }

        builtinChannels->update();
        if (csvProvider)
        {
            csvProvider->update();
        }

        if (lapTimer)
        {
            lapTimer->update();
        }

        if (annunciatorSystem)
        {
            annunciatorSystem->update();
        }

        if (pager)
        {
            pager->update();
        }

        BeginDrawing();

        if (secondaryViewport)
        {
            secondaryViewport->draw();
        }

        if (rotateDisplay)
        {
            BeginMode2D(cam);
        }

        if (pager)
        {
            ClearBackground(BLACK);
            pager->draw();
        }

        if (rotateDisplay)
        {
            EndMode2D();
        }

        EndDrawing();
    }

    secondaryViewport.reset();
    pager.reset();
    annunciatorSystem.reset();

    ui::text::unload();
    CloseWindow();

    rcUploader.reset();
    logger.reset();
    channelManager.reset();
}
