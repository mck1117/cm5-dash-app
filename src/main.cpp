#include "data/channel.h"

#include "io/can_channel_provider.h"

#include "ui/page.h"
#include "ui/gauges/digital_gauge.h"

#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <raylib.h>

#define DISPLAY_WIDTH 1280
#define DISPLAY_HEIGHT 720

#define ROTATE_DISPLAY

std::unique_ptr<ui::Drawable> parseGauge(const nlohmann::json& j, const data::ChannelProviderBase& channels)
{
    std::string channelName = j.at("channel").get<std::string>();
    auto channel = channels.getChannel(channelName);
    if (!channel) {
        std::cout << "channel not found: " << channelName << std::endl;

        static data::Channel c_missing("NOT FOUND", "", 0, 1);
        channel = &c_missing; // TEMPORARY
    }

    std::optional<std::string> label = j.contains("label") ?
        std::make_optional(j.at("label").get<std::string>()) :
        std::nullopt;

    float centerX = j.at("center_x").get<float>() * 1280;
    float centerY = 720 - j.at("center_y").get<float>() * 720;

    float width = j.at("size_hint_x").get<float>() * 1280;
    float height = j.at("size_hint_y").get<float>() * 720;

    Vector2 size = { width, height };

    Vector2 topLeft = { centerX - (width / 2.0f), centerY - (height / 2.0f) };

    std::string type = j.value<std::string>("type", "digital_gauge");
    if (type == "digital_gauge") {
        return std::make_unique<ui::DigitalGauge>(*channel, label, topLeft, size);
    } else if (type == "bargraph") {
        float min = j.value<float>("min", 0.0f);
        float max = j.value<float>("max", 100.0f);

        return std::make_unique<ui::Bargraph>(*channel, label, topLeft, size, min, max);
    } else {
        std::cout << "unknown gauge type: " << type << std::endl;
        return nullptr;
    }
}

std::unique_ptr<ui::Page> parsePage(const nlohmann::json& j, const data::ChannelProviderBase& channels)
{
    auto page = std::make_unique<ui::Page>();

    for (const auto& gaugeJson : j.at("gauges")) {
        auto gauge = parseGauge(gaugeJson, channels);
        if (gauge) {
            page->add(std::move(gauge));
        }
    }

    return page;
}

int main(int /*argc*/, char** /*argv*/)
{
    // read config file
    std::ifstream cfgFile("../config.json");
    nlohmann::json config = nlohmann::json::parse(cfgFile);

    io::CanChannelProvider can0(config.at("can0"));
    auto page = parsePage(config, can0);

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
        cam.target = Vector2{ logicalW/2.0f, logicalH/2.0f };
        cam.offset = Vector2{ screenW/2.0f, screenH/2.0f };
        cam.rotation = -90.0f;        // rotate to landscape
        cam.zoom = 1.0f;

        InitWindow(DISPLAY_HEIGHT, DISPLAY_WIDTH, "dash");
    #else
        InitWindow(DISPLAY_WIDTH, DISPLAY_HEIGHT, "dash");
    #endif

    SetTargetFPS(60);

    while (!WindowShouldClose())
    {
        BeginDrawing();

        #ifdef ROTATE_DISPLAY
            BeginMode2D(cam);
        #endif

        ClearBackground(BLACK);

        page->draw();

        #ifdef ROTATE_DISPLAY
            EndMode2D();
        #endif

        EndDrawing();
    }
}
