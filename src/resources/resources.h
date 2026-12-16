#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Files the dash ships with -- fonts, tracks, configs -- found by name rather than by path, so the
// same config works installed and from a dev build, and a file can be replaced on the car without
// rebuilding the package.
//
// Each resource is <root>/<kind>/<name>, e.g. tracks/ridge_new/ridge.csv. The roots are searched
// in order, and the first match wins:
//   1. $RAYDASH_OVERRIDE_DIR, when set (/etc/default/raydash sets /data/raydash): local
//      replacements and additions, which shadow the shipped files
//   2. <exe dir>/../share/raydash: what the package installs (/usr/share/raydash)
//   3. the source tree's assets/, for a build that hasn't been installed
namespace resources
{

// Kinds, i.e. the subdirectory of each root they live in.
inline constexpr std::string_view kFonts = "fonts";
inline constexpr std::string_view kTracks = "tracks";
inline constexpr std::string_view kConfigs = "configs";

// The roots above, in search order. Ones that don't exist are left in: find() skips them.
std::vector<std::filesystem::path> searchRoots();

// Whether a config value is a path rather than a resource name: absolute, or starting with ./
// or ../ (relative to the working directory). Anything else, slashes included
// ("ridge_new/ridge.csv"), is a name.
bool isPath(std::string_view value);

// Resolves a config value to a file. A path (see isPath()) is returned as is, even if it doesn't
// exist: whatever opens it reports that. A name is the first <root>/<kind>/<name>, or
// <root>/<kind>/<name><extension> when `extension` is given, that is a regular file. nullopt if
// nothing matches, or for an empty value.
std::optional<std::filesystem::path> find(std::string_view kind,
                                          const std::string& value,
                                          std::string_view extension,
                                          const std::vector<std::filesystem::path>& roots);

// The same, searching searchRoots().
std::optional<std::filesystem::path>
find(std::string_view kind, const std::string& value, std::string_view extension = {});

// The config file named on the command line: an existing file (relative to the working
// directory, as command-line paths are) wins, so `raydash my.json` works; otherwise a config
// name, `raydash volvo` being configs/volvo.json. A path (isPath()) comes back as is, like find();
// nullopt if a name matches neither.
std::optional<std::filesystem::path> findConfig(const std::string& arg);

} // namespace resources
