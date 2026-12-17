#include "system_status.h"

#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <istream>

namespace sysinfo
{

namespace
{

std::string trim(const std::string& s)
{
    const auto begin = s.find_first_not_of(" \t\r");
    if (begin == std::string::npos)
    {
        return {};
    }
    const auto end = s.find_last_not_of(" \t\r");
    return s.substr(begin, end - begin + 1);
}

std::string hostname()
{
    std::array<char, 256> buffer{};
    if (gethostname(buffer.data(), buffer.size() - 1) != 0)
    {
        return {};
    }
    return buffer.data();
}

} // namespace

std::optional<AccessPoint> parseAccessPoint(std::istream& in)
{
    AccessPoint ap;

    std::string line;
    while (std::getline(in, line))
    {
        line = trim(line);
        if (line.empty() || line.front() == '#')
        {
            continue;
        }

        const auto equals = line.find('=');
        if (equals == std::string::npos)
        {
            continue;
        }

        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));

        if (key == "ssid")
        {
            ap.ssid = value;
        }
        else if (key == "psk")
        {
            ap.psk = value;
        }
    }

    if (ap.ssid.empty())
    {
        return std::nullopt;
    }
    return ap;
}

std::optional<AccessPoint> readAccessPoint(const std::filesystem::path& file)
{
    std::ifstream in(file);
    if (!in)
    {
        return std::nullopt;
    }
    return parseAccessPoint(in);
}

std::optional<DiskUsage> diskUsage(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return std::nullopt;
    }

    // Walk up to something that exists. absolute() so a relative path ("." by default, or
    // "logs/") still has parents to walk to.
    std::error_code ec;
    std::filesystem::path probe = std::filesystem::absolute(path, ec);
    if (ec)
    {
        return std::nullopt;
    }
    while (!std::filesystem::exists(probe, ec) && probe.has_relative_path())
    {
        probe = probe.parent_path();
    }

    struct statvfs stats{};
    if (statvfs(probe.c_str(), &stats) != 0)
    {
        return std::nullopt;
    }

    const std::uint64_t unit = stats.f_frsize != 0 ? stats.f_frsize : stats.f_bsize;
    return DiskUsage{path, stats.f_blocks * unit, stats.f_bavail * unit};
}

std::string formatBytes(std::uint64_t bytes)
{
    constexpr std::array<const char*, 5> units = {"B", "kB", "MB", "GB", "TB"};

    if (bytes < 1000)
    {
        return std::format("{} B", bytes);
    }

    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1000.0 && unit + 1 < units.size())
    {
        value /= 1000.0;
        unit++;
    }

    // 3 significant figures, near enough: "1.43 GB", "14.3 GB", "143 GB".
    const int digits = value < 10.0 ? 2 : value < 100.0 ? 1 : 0;
    return std::format("{:.{}f} {}", value, digits, units[unit]);
}

std::string wifiQrPayload(const AccessPoint& ap)
{
    const auto escape = [](const std::string& s)
    {
        std::string out;
        for (char c : s)
        {
            if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"')
            {
                out += '\\';
            }
            out += c;
        }
        return out;
    };

    if (ap.psk.empty())
    {
        return std::format("WIFI:T:nopass;S:{};;", escape(ap.ssid));
    }
    return std::format("WIFI:T:WPA;S:{};P:{};;", escape(ap.ssid), escape(ap.psk));
}

std::optional<std::string> webPageUrl(const std::vector<net::InterfaceAddress>& addresses)
{
    if (addresses.empty())
    {
        return std::nullopt;
    }

    const auto ap = std::find_if(
        addresses.begin(), addresses.end(), [](const net::InterfaceAddress& a) { return a.name == "wlan0"; });
    return std::format("http://{}/", (ap != addresses.end() ? *ap : addresses.front()).address);
}

std::string formatDuration(double seconds)
{
    constexpr double minute = 60.0;
    constexpr double hour = 60.0 * minute;
    constexpr double day = 24.0 * hour;

    if (!(seconds >= 0.0)) // also NaN
    {
        return "0 s";
    }
    if (seconds < minute)
    {
        return std::format("{} s", static_cast<long long>(seconds));
    }
    if (seconds < hour)
    {
        return std::format("{} min", static_cast<long long>(seconds / minute));
    }
    if (seconds < 2.0 * day)
    {
        return std::format("{} h", static_cast<long long>(seconds / hour));
    }
    if (seconds > 9999.0 * day)
    {
        return "9999+ days";
    }
    return std::format("{} days", static_cast<long long>(seconds / day));
}

SystemStatus capture(const std::filesystem::path& logDir, const std::filesystem::path& accessPointFile)
{
    return SystemStatus{
        .hostname = hostname(),
        .addresses = net::interfaceAddresses(),
        .accessPoint = readAccessPoint(accessPointFile),
        .logDisk = diskUsage(logDir),
        .logBytesPerSecond = std::nullopt,
    };
}

} // namespace sysinfo
