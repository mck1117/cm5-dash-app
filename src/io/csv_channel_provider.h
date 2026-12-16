#pragma once

#include "data/channel_manager.h"

#include <chrono>
#include <fstream>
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
    // Values arrive at data::now(), so a replay that runs a ReplayClock should set it to the row's
    // sample time first (see nextRowTime()).
    std::optional<double> step();

    // The time of the row the next step() will play, without playing it. nullopt if finished.
    std::optional<double> nextRowTime();

    // The sample time given to every channel set from a row with this time (seconds, as step()
    // returns it). Rows are measurements on the log's own timeline, so this is rowTime after a
    // fixed epoch, whatever the playback rate or skip: durations between samples are log
    // durations. Arrival times, which drive expiry, are data::now() when the row is played.
    data::Clock::time_point sampleTimeOf(double rowTime) const;

    bool isValid() const { return !channels_.empty(); }
    bool isFinished() const { return fileExhausted_ && currentRow_ >= chunkRows_; }

    // Reset playback to beginning. The replayed rows are new measurements, so the timeline moves
    // on: their sample times come after every sample time already given out.
    void reset();

    void setSkip(double seconds) { skipSeconds_ = seconds; }
    void setRate(double rate) { rate_ = rate; }

private:
    static constexpr size_t kChunkSize = 1024;

    struct Row
    {
        double time{0.0};
        std::vector<std::optional<double>> values;
    };

    void parseHeader();
    void allocateBuffer();
    bool readChunk();
    std::string skipMetadata();
    char detectDelimiter(const std::string& line);
    std::vector<std::string> parseLine(const std::string& line, char delimiter);
    size_t parseLineInto(const std::string& line, char delimiter, std::vector<std::string>& fields);
    std::string stripQuotes(const std::string& s);
    std::optional<double> parseValue(const std::string& s);
    int findTimeColumn(const std::vector<std::string>& headers);

    std::ifstream file_;
    char delimiter_{','};
    std::streampos dataStartPos_{0};
    bool fileExhausted_{false};
    size_t numColumns_{0};

    std::vector<data::TimeoutChannel*> channelPtrs_;
    std::vector<Row> rows_;
    size_t chunkRows_{0}; // number of valid rows in current chunk
    int timeColumn_{-1};
    double timeScale_{1.0}; // multiplier to convert file time to seconds

    // Reusable buffers to avoid per-row allocation
    std::string lineBuf_;
    std::vector<std::string> fieldsBuf_;

    void setRow(const Row& row, data::Clock::time_point arrivalTime);

    // sampleTimeOf() is epoch_ + row time
    data::Clock::time_point epoch_{data::Clock::now()};
    std::optional<data::Clock::time_point> lastSampleTime_;

    std::chrono::steady_clock::time_point startTime_;
    size_t currentRow_{0};
    bool started_{false};

    double skipSeconds_{0.0};
    double rate_{1.0};
    std::set<std::string> skipFields_;
};

} // namespace io
