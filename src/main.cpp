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

#include <cstdlib>
#include <csignal>
#include <execinfo.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <set>
#include <nlohmann/json.hpp>
#include <raylib.h>

#define DISPLAY_WIDTH 1280
#define DISPLAY_HEIGHT 720

#define ROTATE_DISPLAY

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
static data::BuiltinChannels* builtinChannels;
static io::CsvChannelProvider* csvProvider;
static std::optional<logging::Logger> logger;
static std::optional<logging::RaceCaptureUploader> rcUploader;
static lap_timer::LapTimer* lapTimer;

namespace
{
auto reload(const std::string& configPath)
{
    rcUploader.reset();
    logger.reset();
    pager.reset();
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

    pager.emplace(config.at("pages"), config.value("pager", nlohmann::json::object()), *channelManager);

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

    return std::filesystem::last_write_time(configPath);
}
} // anonymous namespace

int main(int argc, char** argv)
{
    installCrashHandler();

    std::string filename = argc >= 2 ? argv[1] : "../config.json";

    auto lastConfigTime = reload(filename);

    SetConfigFlags(FLAG_VSYNC_HINT | FLAG_MSAA_4X_HINT);

#ifdef ROTATE_DISPLAY
    // Camera2D cam = {0};

    // Physical screen is portrait
    int screenW = DISPLAY_HEIGHT;
    int screenH = DISPLAY_WIDTH;

    // Logical space you WANT: 1280x720 (landscape)
    int logicalW = DISPLAY_WIDTH;
    int logicalH = DISPLAY_HEIGHT;

    Camera2D cam{};

    // Rotate 90 degrees clockwise around the screen center
    cam.target = Vector2{logicalW / 2.0f, logicalH / 2.0f};
    cam.offset = Vector2{screenW / 2.0f, screenH / 2.0f};
    cam.rotation = 90.0f; // rotate to landscape
    cam.zoom = 1.0f;

    InitWindow(DISPLAY_HEIGHT, DISPLAY_WIDTH, "dash");
#else
    InitWindow(DISPLAY_WIDTH, DISPLAY_HEIGHT, "dash");
#endif

    SetTargetFPS(60);

    while (!WindowShouldClose())
    {
        // Check if config file changed
        auto currentConfigTime = std::filesystem::last_write_time(filename);
        if (currentConfigTime != lastConfigTime)
        {
            std::cout << "Detected config file change, reloading..." << std::endl;
            lastConfigTime = reload(filename);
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

        pager->update();

        BeginDrawing();

#ifdef ROTATE_DISPLAY
        BeginMode2D(cam);
#endif

        ClearBackground(BLACK);

        pager->draw();

#ifdef ROTATE_DISPLAY
        EndMode2D();
#endif

        EndDrawing();
    }

    CloseWindow();

    rcUploader.reset();
    logger.reset();
    pager.reset();
    channelManager.reset();
}
