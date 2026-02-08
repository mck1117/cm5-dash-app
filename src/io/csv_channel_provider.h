#pragma once

#include "data/channel_manager.h"

#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace io
{

class CsvChannelProvider final : public data::ChannelProviderBase
{
public:
    explicit CsvChannelProvider(const std::string& filename,
                                double skipSeconds = 0.0,
                                double rate = 1.0,
                                std::set<std::string> skipFields = {});

    // Call each frame to advance playback (wall-clock driven)
    void update();

    // Advance exactly one CSV row, set channels, return the row's time. nullopt if finished.
    std::optional<double> step();

    bool isValid() const { return !rows_.empty(); }
    bool isFinished() const { return currentRow_ >= rows_.size(); }

    // Reset playback to beginning
    void reset();

    void setSkip(double seconds) { skipSeconds_ = seconds; }
    void setRate(double rate) { rate_ = rate; }

private:
    struct Row
    {
        double time;
        std::vector<std::optional<double>> values;
    };

    void parseFile(const std::string& filename);
    std::string skipMetadata(std::ifstream& file);
    char detectDelimiter(const std::string& line);
    std::vector<std::string> parseLine(const std::string& line, char delimiter);
    std::string stripQuotes(const std::string& s);
    std::optional<double> parseValue(const std::string& s);
    int findTimeColumn(const std::vector<std::string>& headers);

    std::vector<data::TimeoutChannel*> channelPtrs_;
    std::vector<Row> rows_;
    int timeColumn_{-1};
    double timeScale_{1.0}; // multiplier to convert file time to seconds

    std::chrono::steady_clock::time_point startTime_;
    size_t currentRow_{0};
    bool started_{false};

    double skipSeconds_{0.0};
    double rate_{1.0};
    std::set<std::string> skipFields_;
};

} // namespace io
