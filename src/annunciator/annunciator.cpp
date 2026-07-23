#include "annunciator.h"

#include <algorithm>
#include <tuple>

namespace annunciator
{

Level parseLevel(const std::string& s)
{
    if (s == "info")
    {
        return Level::Info;
    }
    if (s == "critical")
    {
        return Level::Critical;
    }

    return Level::Warn;
}

const char* levelName(Level level)
{
    switch (level)
    {
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Critical: return "critical";
    }

    return "warn";
}

void Annunciator::add(std::unique_ptr<Provider> provider)
{
    if (provider)
    {
        providers_.push_back(std::move(provider));
    }
}

void Annunciator::update(std::chrono::steady_clock::time_point now)
{
    active_.clear();

    for (const auto& provider : providers_)
    {
        provider->poll(active_, now);
    }

    std::sort(active_.begin(),
              active_.end(),
              [](const Annunciation& a, const Annunciation& b)
              {
                  // Most severe first, then lowest priority number, then by text
                  // so the ordering is stable frame to frame.
                  return std::tie(b.level, a.priority, a.text) < std::tie(a.level, b.priority, b.text);
              });
}

} // namespace annunciator
