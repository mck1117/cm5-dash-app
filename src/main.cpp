#include "data/channel.h"

#include "ui/page.h"
#include "ui/gauges/digital_gauge.h"

#include <raylib.h>

#define DISPLAY_WIDTH 1280
#define DISPLAY_HEIGHT 720

//#define ROTATE_DISPLAY

// Left column
static data::Channel c_clt("Engine T", 1000);
static data::Channel c_oilp("Oil P", 1000);
static data::Channel c_transt("Trans T", 1000);
static data::Channel c_fuelUsed("Fuel Used", 1000);
static data::Channel c_vbatt("Batt V", 1000);
static data::Channel c_speed("Speed", 1000);
//static data::Channel c_vbatt("Batt V", 1000);


static data::Channel c_predLap("Pred Time", 1000);
static data::Channel c_lapNumber("Lap #", 1000);
static data::Channel c_predDelta("Delta", 1000);



static ui::DigitalGauge clt(c_clt, { 20, 240 }, { 250, 100 });
static ui::DigitalGauge oilp(c_oilp, { 20, 360 }, { 250, 100 });
static ui::DigitalGauge transt(c_transt, { 20, 480 }, { 250, 100 });
static ui::DigitalGauge vbatt(c_vbatt, { 20, 600 }, { 250, 100 });


static ui::DigitalGauge fuelUsed(c_fuelUsed, { 290, 600 }, { 250, 100 });

// Bottom row



// Center lap data
static ui::DigitalGauge predLap(c_predLap, { 290, 240 }, { 520, 220 });
static ui::DigitalGauge lapNumber(c_lapNumber, { 290, 480 }, { 250, 100 });
static ui::DigitalGauge predDelta(c_predDelta, { 890, 305 }, { 310, 125 });




static ui::Page page;

int main(int argc, char** argv)
{
    page.add(clt);
    page.add(oilp);
    page.add(transt);
    page.add(fuelUsed);
    page.add(vbatt);

    page.add(predLap);
    page.add(lapNumber);
    page.add(predDelta);

    SetConfigFlags(FLAG_VSYNC_HINT | FLAG_MSAA_4X_HINT);

    #ifdef ROTATE_DISPLAY
        // Camera2D cam = {0};

        // Physical screen is portrait
        int screenW = DISPLAY_HEIGHT;
        int screenH = DISPLAY_WIDTH;

        // Logical space you WANT: 1280x720 (landscape)
        int logicalW = DISPLAY_WIDTH;
        int logicalH = DISPLAY_HEIGHT;

        Camera2D cam = {0};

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
        //c1.set(c1.get().value_or(0) + 0.1);
        //c2.set(c2.get().value_or(0) + 0.2);

        BeginDrawing();

        #ifdef ROTATE_DISPLAY
            BeginMode2D(cam);
        #endif

        ClearBackground(BLACK);

         //DrawRectangle(20, 20, DISPLAY_WIDTH - 40, DISPLAY_HEIGHT - 40, GREEN);
         //DrawText("hello!", 100, 100, 20, WHITE);

        page.draw();

        #ifdef ROTATE_DISPLAY
            EndMode2D();
        #endif

        EndDrawing();
    }
}
