#include <raylib.h>

#define DISPLAY_WIDTH 1280
#define DISPLAY_HEIGHT 720

//#define ROTATE_DISPLAY

int main(int argc, char** argv)
{
    SetConfigFlags(FLAG_MSAA_4X_HINT);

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
        BeginDrawing();

        #ifdef ROTATE_DISPLAY
            BeginMode2D(cam);
        #endif

        ClearBackground(BLACK);

        DrawRectangle(20, 20, DISPLAY_WIDTH - 40, DISPLAY_HEIGHT - 40, GREEN);
        DrawText("hello!", 100, 100, 20, WHITE);

        #ifdef ROTATE_DISPLAY
            EndMode2D();
        #endif

        EndDrawing();
    }
}
