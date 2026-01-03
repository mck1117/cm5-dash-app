#include "data/channel.h"

#include "io/can_channel_provider.h"

#include "ui/page.h"
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <raylib.h>

#define DISPLAY_WIDTH 1280
#define DISPLAY_HEIGHT 720

#define ROTATE_DISPLAY

int main(int /*argc*/, char** /*argv*/)
{
    // read config file
    std::ifstream cfgFile("../config.json");
    nlohmann::json config = nlohmann::json::parse(cfgFile);

    io::CanChannelProvider can0(config.at("can0"));

    auto page = std::make_unique<ui::Page>(config.at("pages")[0], can0);

    auto r = can0.getChannel("RPM");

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
