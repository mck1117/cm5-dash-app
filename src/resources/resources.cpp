#include "resources.h"

#include "resources_config.h"

#include <cstdlib>
#include <system_error>

namespace resources
{

std::vector<std::filesystem::path> searchRoots()
{
    std::vector<std::filesystem::path> roots;

    if (const char* overrideDir = std::getenv("RAYDASH_OVERRIDE_DIR"); overrideDir && *overrideDir)
    {
        roots.emplace_back(overrideDir);
    }

    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec)
    {
        roots.push_back(exe.parent_path().parent_path() / "share" / "raydash");
    }

    roots.emplace_back(RAYDASH_SOURCE_ASSETS_DIR);
    return roots;
}

bool isPath(std::string_view value)
{
    return value.starts_with('/') || value.starts_with("./") || value.starts_with("../");
}

std::optional<std::filesystem::path> find(std::string_view kind,
                                          const std::string& value,
                                          std::string_view extension,
                                          const std::vector<std::filesystem::path>& roots)
{
    if (value.empty())
    {
        return std::nullopt;
    }

    if (isPath(value))
    {
        return std::filesystem::path(value);
    }

    for (const auto& root : roots)
    {
        auto dir = root / kind;
        std::vector<std::filesystem::path> candidates{dir / value};
        if (!extension.empty())
        {
            candidates.push_back(dir / (value + std::string(extension)));
        }

        for (const auto& candidate : candidates)
        {
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec))
            {
                return candidate;
            }
        }
    }

    return std::nullopt;
}

std::optional<std::filesystem::path> find(std::string_view kind, const std::string& value, std::string_view extension)
{
    return find(kind, value, extension, searchRoots());
}

std::optional<std::filesystem::path> findConfig(const std::string& arg)
{
    std::error_code ec;
    if (!arg.empty() && std::filesystem::is_regular_file(arg, ec))
    {
        return std::filesystem::path(arg);
    }

    return find(kConfigs, arg, ".json");
}

} // namespace resources
