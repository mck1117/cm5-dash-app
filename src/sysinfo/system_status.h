#pragma once

#include "net/interfaces.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

// What the status page shows about the box itself: how to reach it (hostname, addresses, the
// Wi-Fi access point) and how much room the logs have left. Gathered from the OS, not from
// channels: none of it is telemetry, and none of it belongs in the log.
namespace sysinfo
{

// Written by the OS image (cm5-dash-os, dash-wifi-ap) at boot: the access point's SSID and
// password, as `ssid=` and `psk=` lines. Readable by the dash, since it's shown on the screen.
inline constexpr const char* kAccessPointFile = "/data/wifi-ap.conf";

struct AccessPoint
{
    std::string ssid;
    std::string psk;
};

struct DiskUsage
{
    std::filesystem::path path; // what was asked about, not the mount point
    std::uint64_t totalBytes = 0;
    std::uint64_t availableBytes = 0; // to an unprivileged user, as the dash runs

    std::uint64_t usedBytes() const { return totalBytes - std::min(availableBytes, totalBytes); }
};

struct SystemStatus
{
    std::string hostname;
    std::vector<net::InterfaceAddress> addresses;
    std::optional<AccessPoint> accessPoint;  // nullopt: no access point file
    std::optional<DiskUsage> logDisk;        // nullopt: not logging, or the disk couldn't be read
    std::optional<double> logBytesPerSecond; // nullopt: not logging, or no rows yet
};

// `key=value` lines; blank lines and # comments ignored, whitespace around both trimmed.
// nullopt unless there's an ssid (a psk-less file would be an open network: shown as such).
std::optional<AccessPoint> parseAccessPoint(std::istream& in);
std::optional<AccessPoint> readAccessPoint(const std::filesystem::path& file);

// The filesystem `path` is on. A log directory the logger hasn't created yet is measured at its
// nearest existing ancestor, which is where it will be created.
std::optional<DiskUsage> diskUsage(const std::filesystem::path& path);

// What a phone's camera reads to join a Wi-Fi network: WIFI:T:WPA;S:<ssid>;P:<psk>;; with the
// characters that format reserves (\ ; , : ") escaped. No password is an open network (T:nopass).
std::string wifiQrPayload(const AccessPoint& ap);

// The address of the dash's web page for someone on its network: the access point's own address
// (wlan0) when there is one, as that's the network the Wi-Fi QR code joins; else the first
// address. nullopt with no address at all.
std::optional<std::string> webPageUrl(const std::vector<net::InterfaceAddress>& addresses);

// "512 B", "1.4 MB", "28.9 GB": decimal units, as disk sizes are sold.
std::string formatBytes(std::uint64_t bytes);

// "45 s", "12 min", "31 h", "9 days": rounded down, in the largest unit that keeps it above 1
// (hours up to two days), for how long the log disk lasts.
std::string formatDuration(double seconds);

// Everything at once except logBytesPerSecond, which comes from the logger. An empty logDir means the config doesn't
// log.
SystemStatus capture(const std::filesystem::path& logDir,
                     const std::filesystem::path& accessPointFile = kAccessPointFile);

} // namespace sysinfo
