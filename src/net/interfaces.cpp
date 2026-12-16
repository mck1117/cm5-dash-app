#include "interfaces.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cerrno>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace net
{

namespace
{

std::string addressToString(const sockaddr* addr)
{
    if (addr == nullptr || addr->sa_family != AF_INET)
    {
        return {};
    }

    sockaddr_in copy{};
    std::memcpy(&copy, addr, sizeof(copy));

    char buffer[INET_ADDRSTRLEN] = {};
    if (inet_ntop(AF_INET, &copy.sin_addr, buffer, sizeof(buffer)) == nullptr)
    {
        return {};
    }

    return buffer;
}

std::string candidateList(const std::vector<BroadcastInterface>& interfaces)
{
    std::string list;
    for (const BroadcastInterface& candidate : interfaces)
    {
        if (!list.empty())
        {
            list += ", ";
        }
        list += candidate.name;
    }
    return list.empty() ? "none" : list;
}

} // namespace

std::vector<BroadcastInterface> broadcastInterfaces()
{
    ifaddrs* raw = nullptr;
    if (getifaddrs(&raw) != 0)
    {
        throw std::runtime_error("getifaddrs failed: " + std::string(std::strerror(errno)));
    }

    const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> list(raw, &freeifaddrs);

    std::vector<BroadcastInterface> result;

    for (const ifaddrs* ifa = list.get(); ifa != nullptr; ifa = ifa->ifa_next)
    {
        if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET)
        {
            continue;
        }
        if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0)
        {
            continue;
        }
        if ((ifa->ifa_flags & IFF_BROADCAST) == 0 || ifa->ifa_broadaddr == nullptr)
        {
            continue;
        }

        const std::string broadcast = addressToString(ifa->ifa_broadaddr);
        if (broadcast.empty())
        {
            continue;
        }

        result.push_back(BroadcastInterface{ifa->ifa_name, addressToString(ifa->ifa_addr), broadcast});
    }

    return result;
}

std::vector<InterfaceAddress> interfaceAddresses()
{
    ifaddrs* raw = nullptr;
    if (getifaddrs(&raw) != 0)
    {
        return {};
    }

    const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> list(raw, &freeifaddrs);

    std::vector<InterfaceAddress> result;

    for (const ifaddrs* ifa = list.get(); ifa != nullptr; ifa = ifa->ifa_next)
    {
        if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET)
        {
            continue;
        }
        if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0)
        {
            continue;
        }

        std::string address = addressToString(ifa->ifa_addr);
        if (!address.empty())
        {
            result.push_back(InterfaceAddress{ifa->ifa_name, std::move(address)});
        }
    }

    return result;
}

BroadcastInterface selectBroadcastInterface(const std::string& requested)
{
    const std::vector<BroadcastInterface> candidates = broadcastInterfaces();

    if (!requested.empty())
    {
        for (const BroadcastInterface& candidate : candidates)
        {
            if (candidate.name == requested)
            {
                return candidate;
            }
        }

        throw std::runtime_error(
            "broadcast: interface \"" + requested +
            "\" is not an up, broadcast-capable IPv4 interface (candidates: " + candidateList(candidates) + ")");
    }

    if (candidates.empty())
    {
        throw std::runtime_error("broadcast: no up, broadcast-capable IPv4 interface to send on");
    }

    if (candidates.size() > 1)
    {
        throw std::runtime_error("broadcast: several interfaces available (" + candidateList(candidates) +
                                 "); set \"interface\" to choose one");
    }

    return candidates.front();
}

} // namespace net
