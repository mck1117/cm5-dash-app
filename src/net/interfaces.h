#pragma once

#include <string>
#include <vector>

namespace net
{

// One IPv4, broadcast-capable, non-loopback interface, as reported by getifaddrs().
struct BroadcastInterface
{
    std::string name;
    std::string address;
    std::string broadcast;
};

// One IPv4 address of an up, non-loopback interface. IPv4 only: this is for someone to read off
// a screen and type, and every network the dash could be plugged into has IPv4.
struct InterfaceAddress
{
    std::string name;
    std::string address;
};

// Every such address, in the order getifaddrs() reports them (by interface). Empty, not a throw,
// if the list can't be read: it's only ever displayed.
std::vector<InterfaceAddress> interfaceAddresses();

// Administratively up (IFF_UP) is enough -- IFF_RUNNING is not required, so a dash that boots
// before the streamer box is plugged in still selects the right interface and starts sending
// into a cable nobody is on yet.
std::vector<BroadcastInterface> broadcastInterfaces();

// `requested` empty means auto-select, which only succeeds when the choice is unambiguous.
// Throws std::runtime_error naming the candidates otherwise: silently picking one of several
// interfaces would put the telemetry on the modem's network as readily as on the car's.
BroadcastInterface selectBroadcastInterface(const std::string& requested);

} // namespace net
