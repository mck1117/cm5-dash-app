#include "ui/secondary_viewport.h"

#include <raylib.h>
#include <rlgl.h>
#include <GLES2/gl2.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ui
{

SecondaryViewport::SecondaryViewport(
    const nlohmann::json& cfg, const data::ChannelProvider& channels, int inheritedFd)
    : width_(cfg.value("width", 1280))
    , height_(cfg.value("height", 720))
    , pipePath_(cfg.value("pipe", "/tmp/raydash_overlay"))
    , renderTex_(LoadRenderTexture(width_, height_))
    , page_(cfg, channels, PageDimensions{ static_cast<float>(width_), static_cast<float>(height_) })
    , pipeFd_(inheritedFd)
    , pixelBuf_(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4)
    , frameBuffer_(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4)
{
    if (mkfifo(pipePath_.c_str(), 0600) != 0 && errno != EEXIST)
    {
        std::cerr << "overlay: mkfifo(" << pipePath_ << "): " << std::strerror(errno) << "\n";
    }

    int overlayRate = cfg.value("rate", 0);
    if (overlayRate > 0)
    {
        frameInterval_ = std::chrono::nanoseconds(1'000'000'000LL / overlayRate);
    }

    // Start write thread last, after all members are initialised.
    writeThread_ = std::thread([this] { writeThreadFunc(); });
}

SecondaryViewport::~SecondaryViewport()
{
    stopThread_ = true;
    frameCV_.notify_all();
    if (writeThread_.joinable())
    {
        writeThread_.join();
    }
    if (pipeFd_ != -1)
    {
        close(pipeFd_);
    }
    UnloadRenderTexture(renderTex_);
}

int SecondaryViewport::releasePipe()
{
    stopThread_ = true;
    frameCV_.notify_all();
    if (writeThread_.joinable())
    {
        writeThread_.join();
    }
    int fd = pipeFd_;
    pipeFd_ = -1; // prevent destructor from closing it
    return fd;
}

void SecondaryViewport::tryOpenPipe()
{
    // O_NONBLOCK so open() returns immediately when no reader is attached.
    int fd = open(pipePath_.c_str(), O_WRONLY | O_NONBLOCK);
    if (fd == -1)
    {
        if (errno != ENXIO)
        {
            std::cerr << "overlay: open(" << pipePath_ << "): " << std::strerror(errno) << "\n";
        }
        return;
    }

    // Switch to blocking writes; poll() will handle interruptibility.
    int flags = fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);

    // Set pipe buffer to exactly one frame so the write thread blocks after
    // each frame until ffmpeg consumes it, preventing burst writes.
    long frameBytes = static_cast<long>(width_) * static_cast<long>(height_) * 4;
    fcntl(fd, F_SETPIPE_SZ, frameBytes);

    pipeFd_ = fd;
}

void SecondaryViewport::writeThreadFunc()
{
    std::vector<uint8_t> localBuf;
    localBuf.resize(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4);

    // nextWriteTime gates how fast we write to the pipe, independently of how
    // fast ffmpeg reads. Initialised on the first frame so there is no delay.
    std::chrono::steady_clock::time_point nextWriteTime{};
    bool firstFrame = true;

    while (true)
    {
        {
            std::unique_lock<std::mutex> lock(frameMutex_);
            frameCV_.wait(lock, [this] { return frameReady_ || stopThread_.load(); });
            if (stopThread_)
            {
                break;
            }
            frameReady_ = false;
            std::swap(localBuf, frameBuffer_); // take ownership; release lock while writing
        }

        // Pace writes to the configured overlay rate so ffmpeg receives frames
        // at a steady interval regardless of how eagerly it reads from the pipe.
        if (frameInterval_.count() > 0)
        {
            if (firstFrame)
            {
                nextWriteTime = std::chrono::steady_clock::now();
                firstFrame = false;
            }
            else
            {
                std::this_thread::sleep_until(nextWriteTime);
                if (stopThread_.load())
                {
                    break;
                }
            }
            // Clamp so we don't accumulate debt if we fall behind.
            nextWriteTime = std::max(nextWriteTime, std::chrono::steady_clock::now()) + frameInterval_;
        }

        if (pipeFd_ == -1)
        {
            tryOpenPipe();
            if (pipeFd_ == -1)
            {
                continue; // no reader yet; discard frame
            }
        }

        // Write loop using poll() so stopThread_ is checked periodically and
        // shutdown is never blocked waiting for a slow or absent ffmpeg reader.
        const uint8_t* ptr = localBuf.data();
        size_t remaining = localBuf.size();
        while (remaining > 0 && !stopThread_.load())
        {
            struct pollfd pfd{ pipeFd_, POLLOUT, 0 };
            int ret = poll(&pfd, 1, 50); // 50 ms timeout
            if (stopThread_.load())
            {
                break;
            }
            if (ret < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                close(pipeFd_);
                pipeFd_ = -1;
                break;
            }
            if (ret == 0)
            {
                continue; // timeout — loop back and re-check stopThread_
            }
            if (pfd.revents & (POLLHUP | POLLERR))
            {
                close(pipeFd_);
                pipeFd_ = -1;
                break;
            }
            ssize_t n = write(pipeFd_, ptr, remaining);
            if (n < 0)
            {
                if (errno == EINTR || errno == EAGAIN)
                {
                    continue;
                }
                if (errno == EPIPE)
                {
                    close(pipeFd_);
                    pipeFd_ = -1;
                }
                break;
            }
            ptr += static_cast<size_t>(n);
            remaining -= static_cast<size_t>(n);
        }
    }
}

void SecondaryViewport::draw()
{
    // Rate limiting: skip render and readback entirely if too soon.
    if (frameInterval_.count() > 0)
    {
        auto now = std::chrono::steady_clock::now();
        if (now - lastFrameTime_ < frameInterval_)
        {
            return;
        }
        lastFrameTime_ = now;
    }

    BeginTextureMode(renderTex_);
    ClearBackground(BLANK);
    page_.draw();
    EndTextureMode();

    // GPU readback directly into our pre-allocated buffer, avoiding the
    // malloc + memcpy that LoadImageFromTexture would incur.
    rlEnableFramebuffer(renderTex_.id);
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, pixelBuf_.data());
    rlDisableFramebuffer();

    // Hand the frame to the write thread.
    // try_lock: if the write thread is mid-write it doesn't hold the lock,
    // so this almost always succeeds; we replace any previously queued frame.
    {
        std::unique_lock<std::mutex> lock(frameMutex_, std::try_to_lock);
        if (lock.owns_lock())
        {
            std::swap(pixelBuf_, frameBuffer_);
            frameReady_ = true;
        }
        // else: write thread is processing the condition variable path; drop frame.
    }
    frameCV_.notify_one();
}

} // namespace ui
