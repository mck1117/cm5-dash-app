#include "app/config_validate.h"
#include "app/dash_state.h"
#include "data/builtin_channels.h"
#include "data/rollover_accumulator.h"
#include "io/csv_channel_provider.h"
#include "laps/lap_timer.h"
#include "net/network_channel_provider.h"
#include "resources/resources.h"
#include "ui/secondary_viewport.h"
#include "ui/text.h"

#include <algorithm>
#include <cstdlib>
#include <csignal>
#include <execinfo.h>
#include <unistd.h>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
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

namespace
{

// Reads and parses the config file, then runs it through app::validate(). Pure: never touches
// live state, so it's safe to call on every reload attempt regardless of whether we end up
// applying the result. On any failure (I/O, parse, or validation) returns nullopt and appends
// to `messages`; non-fatal warnings are appended too, so the caller can still show them even
// when the config goes on to build successfully.
std::optional<nlohmann::json> readAndValidate(const std::string& configPath, std::vector<std::string>& messages)
{
    std::ifstream cfgFile(configPath);
    if (!cfgFile)
    {
        messages.push_back(configPath + ": could not open file");
        return std::nullopt;
    }

    nlohmann::json config;
    try
    {
        config = nlohmann::json::parse(cfgFile, nullptr, true, true);
    }
    catch (const nlohmann::json::exception& e)
    {
        messages.push_back(std::string("JSON parse error: ") + e.what());
        return std::nullopt;
    }

    auto result = app::validate(config);
    messages.insert(messages.end(), result.errors.begin(), result.errors.end());
    messages.insert(messages.end(), result.warnings.begin(), result.warnings.end());

    if (!result.ok())
    {
        return std::nullopt;
    }

    return config;
}

enum class ApplyOutcome
{
    Applied,            // state now reflects `config`
    RevertedToFallback, // config's own build threw; state now reflects `fallback` again
    Failed,             // both builds threw (or there was no fallback); state is null
};

// Builds a DashState from `config`. On failure, logs the error and retries once from
// `fallback` (normally the last-known-good config) so a build-time throw -- something
// validate() couldn't see, like a provider constructor rejecting an otherwise well-formed
// value -- doesn't leave the dash worse off than before the attempt. `state` is reset either
// way; a fallback failure (or no fallback to try) leaves it null.
ApplyOutcome applyConfig(std::unique_ptr<app::DashState>& state,
                         const nlohmann::json& config,
                         const nlohmann::json& fallback,
                         std::vector<std::string>& messages)
{
    state.reset();

    try
    {
        state = app::buildDashState(config);
        return ApplyOutcome::Applied;
    }
    catch (const std::exception& e)
    {
        messages.push_back(std::string("Failed to apply config: ") + e.what());
    }

    if (fallback.is_null())
    {
        return ApplyOutcome::Failed;
    }

    try
    {
        state = app::buildDashState(fallback);
        messages.push_back("Reverted to last known-good config");
        return ApplyOutcome::RevertedToFallback;
    }
    catch (const std::exception& e)
    {
        messages.push_back(std::string("Failed to revert to last known-good config: ") + e.what());
        return ApplyOutcome::Failed;
    }
}

// `font` is a font resource name (or a path, see resources::isPath()). One
// that won't load falls back to the bundled default rather than raylib's tiny built-in font,
// and says so in the config banner -- otherwise a bad value just quietly changes how the dash
// looks.
void applyFontConfig(const nlohmann::json& config, std::vector<std::string>& messages)
{
    std::string font = config.value<std::string>("font", ui::text::kDefaultFont);

    auto path = resources::find(resources::kFonts, font, ".ttf");
    if (path && ui::text::load(path->string()))
    {
        return;
    }

    auto fallback = resources::find(resources::kFonts, ui::text::kDefaultFont, ".ttf");
    if (font != ui::text::kDefaultFont && fallback && ui::text::load(fallback->string()))
    {
        messages.push_back("Failed to load font " + font + "; using " + ui::text::kDefaultFont);
        return;
    }

    messages.push_back("Failed to load font " + font + "; using raylib's built-in font");
}

// Draws a persistent error bar across the bottom of the screen. Independent of the pager and
// the annunciator -- both are config-built and either can be null after a failed reload, which
// is exactly when this needs to still work.
void drawConfigBanner(const std::vector<std::string>& messages,
                      const std::string& configPath,
                      int logicalW,
                      int logicalH)
{
    if (messages.empty())
    {
        return;
    }

    float barHeight = logicalH * 0.12f;
    float top = static_cast<float>(logicalH) - barHeight;
    DrawRectangle(0, static_cast<int>(top), logicalW, static_cast<int>(barHeight), Color{120, 0, 0, 230});

    float pad = barHeight * 0.12f;
    float fontSize = barHeight * 0.28f;

    std::string line2 = messages.front();
    if (messages.size() > 1)
    {
        line2 += std::format(" (+{} more)", messages.size() - 1);
    }

    ui::text::draw(configPath.c_str(), Vector2{pad, top + pad}, fontSize, WHITE);
    ui::text::draw(line2.c_str(), Vector2{pad, top + pad * 2 + fontSize}, fontSize, WHITE);
}

} // anonymous namespace

int main(int argc, char** argv)
{
    installCrashHandler();

    // Ignore SIGPIPE so that writing to a pipe whose read end has been closed
    // returns EPIPE from write() instead of killing the process.
    signal(SIGPIPE, SIG_IGN);

    // A config file, or the name of a config resource (`raydash volvo`). Resolved once: a config
    // dropped into the override directory later is picked up at the next start, not by the
    // hot reload below, which watches the file chosen here.
    std::string configArg = argc >= 2 ? argv[1] : "../config.json";
    auto configPath = resources::findConfig(configArg);
    std::string filename = configPath ? configPath->string() : configArg;

    std::unique_ptr<app::DashState> state;
    std::optional<ui::SecondaryViewport> secondaryViewport;
    nlohmann::json lastGoodConfig;                        // null until the first successful build
    nlohmann::json lastConfig = nlohmann::json::object(); // whatever `state` currently reflects
    std::vector<std::string> configErrors;

    {
        std::vector<std::string> messages;
        auto parsed = readAndValidate(filename, messages);
        if (parsed)
        {
            // No fallback exists yet at startup, so this can only Apply or Failed.
            if (applyConfig(state, *parsed, lastGoodConfig, messages) == ApplyOutcome::Applied)
            {
                lastGoodConfig = *parsed;
                lastConfig = *parsed;
            }
        }
        // A bad config at boot brings up a black screen with the error banner rather than
        // exiting: there's nothing to fall back to, and the dash may be the only display in
        // the car.
        configErrors = std::move(messages);
    }

    SetConfigFlags(FLAG_MSAA_4X_HINT);
    InitWindow(0, 0, "dash"); // 0,0 = native resolution on DRM
    if (!IsWindowReady())
    {
        // raylib logs the reason above. Without a window the main loop would end at once and
        // exit 0, which systemd treats as a clean stop and never restarts; fail loudly instead.
        std::cerr << "raydash: failed to open the display window; exiting\n";
        return EXIT_FAILURE;
    }
    applyFontConfig(lastConfig, configErrors);

    int screenW = GetScreenWidth();
    int screenH = GetScreenHeight();
    bool rotateDisplay = screenH > screenW;

    // Logical space: always landscape (wider than tall)
    int logicalW = rotateDisplay ? screenH : screenW;
    int logicalH = rotateDisplay ? screenW : screenH;

    Camera2D cam{};
    if (rotateDisplay)
    {
        cam.target = Vector2{logicalW / 2.0f, logicalH / 2.0f};
        cam.offset = Vector2{screenW / 2.0f, screenH / 2.0f};
        cam.rotation = -90.0f;
        cam.zoom = 1.0f;
    }

    if (state && lastConfig.contains("overlay"))
    {
        secondaryViewport.emplace(lastConfig.at("overlay"), *state->channelManager, state->lapTimers);
    }

    // Rebuilds live state from `parsed`. Taken by value because one caller passes lastConfig
    // itself, which this assigns to. Shared by the two things that can invalidate the current
    // state: the config file changing on disk, and a network publisher's channel list changing.
    auto rebuild = [&](nlohmann::json parsed, std::vector<std::string>& messages)
    {
        // Only touch live state once the new config is known-parseable: release the pipe fd
        // before reload destroys the viewport so ffmpeg's read end stays open across the
        // reload.
        int inheritedFd = -1;
        if (secondaryViewport)
        {
            inheritedFd = secondaryViewport->releasePipe();
        }
        secondaryViewport.reset();

        auto outcome = applyConfig(state, parsed, lastGoodConfig, messages);
        if (outcome == ApplyOutcome::Applied)
        {
            lastGoodConfig = parsed;
            lastConfig = std::move(parsed);
        }
        else if (outcome == ApplyOutcome::RevertedToFallback)
        {
            lastConfig = lastGoodConfig;
        }

        if (state)
        {
            applyFontConfig(lastConfig, messages);

            if (lastConfig.contains("overlay"))
            {
                secondaryViewport.emplace(
                    lastConfig.at("overlay"), *state->channelManager, state->lapTimers, inheritedFd);
                inheritedFd = -1; // ownership taken by new viewport
            }
        }

        if (inheritedFd != -1)
        {
            close(inheritedFd); // overlay removed from config, or both builds failed
        }
    };

    // A network publisher whose channel list changes invalidates the receiving provider's
    // channels, and with them every gauge pointer and the log header -- so it forces the same
    // full rebuild a config change does. Rate-limited because two publishers fighting over one
    // port would otherwise rebuild the dash every frame.
    constexpr auto kEpochRebuildInterval = std::chrono::seconds(5);
    auto lastEpochRebuild = std::chrono::steady_clock::now() - kEpochRebuildInterval;

    // Debounce state for the mtime-triggered reload below.
    std::error_code initialEc;
    auto lastSeenTime = std::filesystem::last_write_time(filename, initialEc);
    auto lastAttemptedTime = lastSeenTime;
    std::optional<std::chrono::steady_clock::time_point> pendingSince;
    constexpr auto kDebounce = std::chrono::milliseconds(200);

    while (!WindowShouldClose())
    {
        // Check if config file changed. The std::error_code overload never throws, so a file
        // that's briefly absent (an editor that deletes-then-recreates rather than renaming)
        // just skips this iteration instead of taking the main loop down.
        std::error_code ec;
        auto currentConfigTime = std::filesystem::last_write_time(filename, ec);

        if (!ec)
        {
            if (currentConfigTime != lastSeenTime)
            {
                // mtime moved -- start (or restart) the debounce window rather than reloading
                // immediately, so a non-atomic in-place write isn't read mid-flight.
                lastSeenTime = currentConfigTime;
                pendingSince = std::chrono::steady_clock::now();
            }
            else if (pendingSince && currentConfigTime != lastAttemptedTime &&
                     std::chrono::steady_clock::now() - *pendingSince >= kDebounce)
            {
                // Stable for long enough, and not the same mtime we already attempted (so a
                // config that fails validation isn't retried every single frame).
                pendingSince.reset();
                lastAttemptedTime = currentConfigTime;

                std::cout << "Detected config file change, reloading..." << std::endl;

                std::vector<std::string> messages;
                auto parsed = readAndValidate(filename, messages);

                if (parsed)
                {
                    rebuild(*parsed, messages);
                }
                // else: validation failed outright, live state and the viewport are untouched.

                configErrors = std::move(messages);
            }
        }

        if (state && state->netProvider && state->netProvider->epochChanged() &&
            std::chrono::steady_clock::now() - lastEpochRebuild >= kEpochRebuildInterval)
        {
            lastEpochRebuild = std::chrono::steady_clock::now();
            std::cout << "Network channel list changed, rebuilding..." << std::endl;

            std::vector<std::string> messages;
            rebuild(lastConfig, messages);
            configErrors = std::move(messages);
        }

        if (state && state->builtinChannels)
        {
            state->builtinChannels->update();
        }
        if (state && state->csvProvider)
        {
            state->csvProvider->update();
        }

        if (state)
        {
            for (auto* lapTimer : state->lapTimers)
            {
                lapTimer->update();
            }

            for (auto* accumulator : state->accumulators)
            {
                accumulator->update();
            }
        }

        if (state && state->annunciatorSystem)
        {
            state->annunciatorSystem->update();
        }

        if (state && state->pager)
        {
            state->pager->update();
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

        ClearBackground(BLACK);

        if (state && state->pager)
        {
            state->pager->draw();
        }

        // Config problems, plus anything a lap timer has found at runtime (position channels
        // that never read as one fix). Copied only when there's something to add.
        if (state && std::any_of(state->lapTimers.begin(),
                                 state->lapTimers.end(),
                                 [](const auto* timer) { return timer->problem().has_value(); }))
        {
            std::vector<std::string> messages = configErrors;
            for (const auto* timer : state->lapTimers)
            {
                if (timer->problem())
                {
                    messages.push_back(*timer->problem());
                }
            }
            drawConfigBanner(messages, filename, logicalW, logicalH);
        }
        else
        {
            drawConfigBanner(configErrors, filename, logicalW, logicalH);
        }

        if (rotateDisplay)
        {
            EndMode2D();
        }

        EndDrawing();
    }

    secondaryViewport.reset();
    state.reset();

    ui::text::unload();
    CloseWindow();
}
