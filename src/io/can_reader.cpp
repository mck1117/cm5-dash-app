#include "can_reader.h"

#include <iostream>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <linux/can/raw.h>

namespace io {

CanReader::CanReader() : sock_(-1), running_(false) {}

CanReader::~CanReader() {
    close();
}

bool CanReader::open(const char* device, FrameCallback callback) {
    std::cout << "Opening CAN device: " << device << std::endl;

    sock_ = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (sock_ < 0) {
        std::cerr << "Error creating socket: " << strerror(errno) << std::endl;
        return false;
    }

    // Set socket timeout for clean shutdown
    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct ifreq ifr;
    std::strncpy(ifr.ifr_name, device, IFNAMSIZ - 1);
    ifr.ifr_name[IFNAMSIZ - 1] = '\0';

    if (ioctl(sock_, SIOCGIFINDEX, &ifr) < 0) {
        std::cerr << "Error getting interface index (" << device << "): " << strerror(errno) << std::endl;
        ::close(sock_);
        sock_ = -1;
        return false;
    }

    struct sockaddr_can addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;

    if (bind(sock_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        std::cerr << "Error binding CAN socket (" << device << "): " << strerror(errno) << std::endl;
        ::close(sock_);
        sock_ = -1;
        return false;
    }

    std::cout << "Opened CAN device: " << device << std::endl;
    
    // Start processing thread
    running_ = true;
    callback_ = callback;
    thread_ = std::thread(&CanReader::processLoop, this);

    return true;
}

void CanReader::close() {
    if (running_) {
        running_ = false;
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    if (sock_ >= 0) {
        ::close(sock_);
        sock_ = -1;
    }
}

void CanReader::processLoop() {
    struct can_frame frame;

    while (running_) {
        ssize_t nbytes = read(sock_, &frame, sizeof(frame));

        if (nbytes < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // Timeout, check running_ flag and continue
                continue;
            }
            std::cerr << "Error reading frame: " << strerror(errno) << std::endl;
            break;
        }
        
        if (nbytes < sizeof(frame)) {
            std::cerr << "Incomplete frame read" << std::endl;
            continue;
        }

        // Pass frame to callback
        if (callback_) {
            CanFrame outFrame;

            outFrame.id = frame.can_id & 0x1FFFFFFF; // Mask out flags
            outFrame.dlc = frame.can_dlc;
            std::memcpy(outFrame.data, frame.data, 8);

            callback_(outFrame);
        }
    }

    std::cout << "Processing thread stopped" << std::endl;
}

} // namespace io
