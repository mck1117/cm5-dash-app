#pragma once

#include "ui/page.h"

#include <nlohmann/json.hpp>
#include <raylib.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace data
{
struct ChannelProvider;
}

namespace ui
{

// Renders a single Page to an off-screen RenderTexture2D and writes raw RGBA
// frames to a named pipe each frame, for compositing with ffmpeg.
//
// The named pipe receives raw RGBA pixels, width*height*4 bytes per frame,
// with rows stored bottom-to-top (OpenGL convention). Use -vf vflip in
// ffmpeg to correct orientation, e.g.:
//   ffmpeg -f rawvideo -pixel_format rgba -video_size WxH -framerate 30
//          -i /tmp/raydash_overlay -vf vflip output.mp4
//
// Blocking pipe writes happen on a background thread so the main display
// loop is never stalled. If the write thread is busy when a new frame
// arrives, the older queued frame is replaced (drop-oldest policy).
//
// Requires InitWindow() to have been called before construction.
// draw() must be called inside BeginDrawing()/EndDrawing() but outside any
// BeginMode2D()/EndMode2D() pair.
class SecondaryViewport
{
public:
    // lapTimers: optional, only needed by an overlay page carrying a track map.
    // inheritedFd: open pipe fd from a previous instance (survives config reload).
    // Pass -1 (default) to open a fresh connection.
    SecondaryViewport(const nlohmann::json& cfg,
                      const data::ChannelProvider& channels,
                      const std::vector<lap_timer::LapTimer*>& lapTimers = {},
                      int inheritedFd = -1);
    ~SecondaryViewport();

    SecondaryViewport(const SecondaryViewport&) = delete;
    SecondaryViewport& operator=(const SecondaryViewport&) = delete;
    SecondaryViewport(SecondaryViewport&&) = delete;
    SecondaryViewport& operator=(SecondaryViewport&&) = delete;

    // Renders the page off-screen, reads back pixels, and hands the frame to
    // the background write thread. Drops the frame if a previous one is still
    // queued (write thread hasn't started on it yet).
    void draw();

    // Stops the write thread and returns the pipe fd without closing it,
    // so the caller can hand it to a new instance across a config reload.
    // After this call the object must be destroyed; draw() must not be called.
    // Returns -1 if no pipe was open.
    int releasePipe();

private:
    void tryOpenPipe(); // called only from write thread
    void writeThreadFunc();

    int width_;
    int height_;
    std::string pipePath_;
    RenderTexture2D renderTex_{};
    Page page_;
    int pipeFd_{-1}; // owned exclusively by write thread after construction

    std::vector<uint8_t> pixelBuf_;    // main thread: GPU readback target
    std::vector<uint8_t> frameBuffer_; // shared: protected by frameMutex_
    std::mutex frameMutex_;
    std::condition_variable frameCV_;
    bool frameReady_{false};
    std::atomic<bool> stopThread_{false};
    std::thread writeThread_;
};

} // namespace ui
