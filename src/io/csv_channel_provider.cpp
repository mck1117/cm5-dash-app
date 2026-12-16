#include "csv_channel_provider.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <sstream>

namespace io
{

CsvChannelProvider::CsvChannelProvider(const std::string& filename,
                                       double skipSeconds,
                                       double rate,
                                       std::set<std::string> skipFields,
                                       std::vector<std::vector<std::string>> sampleGroups)
    : skipSeconds_(skipSeconds)
    , rate_(rate)
    , skipFields_(std::move(skipFields))
{
    file_.open(filename);
    if (!file_.is_open())
    {
        std::cerr << "CsvChannelProvider: Could not open file: " << filename << std::endl;
        return;
    }

    std::cout << "CsvChannelProvider: Loading " << filename << std::endl;
    parseHeader();
    allocateBuffer();
    readChunk();

    std::vector<std::string> names(numColumns_);
    for (size_t i = 0; i < numColumns_; ++i)
    {
        if (channelPtrs_[i])
        {
            names[i] = channelPtrs_[i]->name();
        }
    }
    assignSampleGroups(sampleGroups, names);
}

std::unique_ptr<CsvChannelProvider> CsvChannelProvider::fromConfig(const nlohmann::json& config)
{
    std::set<std::string> skipFields;
    if (config.contains("skipFields"))
    {
        for (const auto& field : config.at("skipFields"))
        {
            skipFields.insert(field.get<std::string>());
        }
    }

    std::vector<std::vector<std::string>> sampleGroups;
    if (config.contains("sampleGroups"))
    {
        for (const auto& group : config.at("sampleGroups"))
        {
            sampleGroups.push_back(group.get<std::vector<std::string>>());
        }
    }

    return std::make_unique<CsvChannelProvider>(config.at("file").get<std::string>(),
                                                config.value("skip", 0.0),
                                                config.value("rate", 1.0),
                                                std::move(skipFields),
                                                std::move(sampleGroups));
}

void CsvChannelProvider::assignSampleGroups(const std::vector<std::vector<std::string>>& groups,
                                            const std::vector<std::string>& names)
{
    groupOf_.assign(numColumns_, -1);

    for (const auto& group : groups)
    {
        SampleGroup g;
        for (const auto& name : group)
        {
            auto it = std::find(names.begin(), names.end(), name);
            if (name.empty() || it == names.end())
            {
                std::cerr << "CsvChannelProvider: sample group column not found: " << name << std::endl;
                continue;
            }

            const size_t column = static_cast<size_t>(it - names.begin());
            if (groupOf_[column] >= 0)
            {
                std::cerr << "CsvChannelProvider: column " << name << " is in more than one sample group; "
                          << "keeping the first" << std::endl;
                continue;
            }

            groupOf_[column] = static_cast<int>(groups_.size());
            g.columns.push_back(column);
        }

        if (!g.columns.empty())
        {
            g.lastValues.resize(g.columns.size());
            groups_.push_back(std::move(g));
        }
    }
}

void CsvChannelProvider::reset()
{
    file_.clear();
    file_.seekg(dataStartPos_);
    fileExhausted_ = false;
    chunkRows_ = 0;
    currentRow_ = 0;
    started_ = false;
    readChunk();

    for (auto& group : groups_)
    {
        std::fill(group.lastValues.begin(), group.lastValues.end(), std::nullopt);
        group.sampleTime.reset();
    }

    if (lastSampleTime_ && chunkRows_ > 0)
    {
        // Restart the timeline a second after the last sample given out, so no replayed row shares
        // (or precedes) the sample time of one already played.
        epoch_ = *lastSampleTime_ + std::chrono::seconds(1) -
                 std::chrono::duration_cast<data::Clock::duration>(std::chrono::duration<double>(rows_[0].time));
    }
}

data::Clock::time_point CsvChannelProvider::sampleTimeOf(double rowTime) const
{
    return epoch_ + std::chrono::duration_cast<data::Clock::duration>(std::chrono::duration<double>(rowTime));
}

void CsvChannelProvider::setRow(const Row& row, data::Clock::time_point arrivalTime)
{
    // A row is one measurement: every ungrouped channel from it gets the same sample time.
    const auto sampleTime = sampleTimeOf(row.time);

    // A group is measured anew on a row where any of its columns changed (or came back after a
    // blank); otherwise the row just repeats it, and it keeps the time of the row it changed on.
    for (auto& group : groups_)
    {
        bool changed = !group.sampleTime;
        for (size_t k = 0; k < group.columns.size(); ++k)
        {
            const auto& value = row.values[group.columns[k]];
            if (value && (!group.lastValues[k] || *group.lastValues[k] != *value))
            {
                changed = true;
            }
            group.lastValues[k] = value;
        }

        if (changed)
        {
            group.sampleTime = sampleTime;
        }
    }

    for (size_t i = 0; i < numColumns_ && i < channelPtrs_.size(); ++i)
    {
        if (row.values[i].has_value() && channelPtrs_[i])
        {
            const auto time = groupOf_[i] >= 0 ? *groups_[groupOf_[i]].sampleTime : sampleTime;
            channelPtrs_[i]->set(row.values[i].value(), time, arrivalTime);
        }
    }

    lastSampleTime_ = sampleTime;
}

std::optional<double> CsvChannelProvider::nextRowTime()
{
    if (currentRow_ >= chunkRows_)
    {
        if (!readChunk())
        {
            return std::nullopt;
        }
    }

    return rows_[currentRow_].time;
}

std::optional<double> CsvChannelProvider::step()
{
    if (!nextRowTime())
    {
        return std::nullopt;
    }

    const auto& row = rows_[currentRow_];
    setRow(row, data::now());

    ++currentRow_;
    return row.time;
}

void CsvChannelProvider::update()
{
    if (isFinished())
    {
        return;
    }

    // Pacing is always on the real clock. Every row played this call arrived now, whatever its own
    // time.
    const auto realNow = data::Clock::now();
    const auto arrivalTime = data::now();

    if (!started_)
    {
        startTime_ = realNow;
        started_ = true;
    }

    auto elapsed = std::chrono::duration<double>(realNow - startTime_).count();

    // Calculate playback time: apply rate scaling and skip offset
    double playbackTime = elapsed * rate_ + skipSeconds_;

    // Process all rows that should have played by now
    while (!isFinished())
    {
        if (currentRow_ >= chunkRows_)
        {
            if (!readChunk())
            {
                break;
            }
        }

        const auto& row = rows_[currentRow_];

        if (row.time > playbackTime)
        {
            // Not time for this row yet
            break;
        }

        setRow(row, arrivalTime);

        ++currentRow_;
    }
}

void CsvChannelProvider::parseHeader()
{
    // Skip metadata and get first data line (the header)
    std::string headerLine = skipMetadata();
    if (headerLine.empty())
    {
        std::cerr << "CsvChannelProvider: No header found in file" << std::endl;
        return;
    }

    // Peek at first data line to detect delimiter (more reliable than header)
    std::streampos posAfterHeaderLine = file_.tellg();
    std::string firstDataPeek;
    while (std::getline(file_, firstDataPeek))
    {
        size_t start = firstDataPeek.find_first_not_of(" \t\r\n");
        if (start != std::string::npos)
        {
            break;
        }
    }
    file_.seekg(posAfterHeaderLine);

    // Use data line for delimiter detection since header may have embedded metadata
    delimiter_ = detectDelimiter(firstDataPeek.empty() ? headerLine : firstDataPeek);

    std::vector<std::string> headers = parseLine(headerLine, delimiter_);

    if (headers.empty())
    {
        std::cerr << "CsvChannelProvider: No columns found in header" << std::endl;
        return;
    }

    // Check for pipe-separated header format like "Name"|"Unit"|min|max|rate
    // If found, extract just the channel names and units
    std::vector<std::string> units(headers.size());
    for (size_t i = 0; i < headers.size(); ++i)
    {
        auto& h = headers[i];
        size_t pipePos = h.find('|');
        if (pipePos != std::string::npos)
        {
            // Extract unit from second pipe-separated field
            size_t secondPipePos = h.find('|', pipePos + 1);
            if (secondPipePos != std::string::npos)
            {
                std::string unit = h.substr(pipePos + 1, secondPipePos - pipePos - 1);
                units[i] = stripQuotes(unit);
            }
            // Keep just the channel name (first field)
            h = stripQuotes(h.substr(0, pipePos));
        }
    }

    // Find time column
    timeColumn_ = findTimeColumn(headers);
    if (timeColumn_ < 0)
    {
        std::cerr << "CsvChannelProvider: No time column found" << std::endl;
        return;
    }

    std::cout << "CsvChannelProvider: Time column: " << headers[timeColumn_] << " (index " << timeColumn_ << ")"
              << std::endl;

    // Check if there's a units row (next non-empty line starting with a unit-like value)
    std::string unitsLine;
    std::streampos posAfterHeader = file_.tellg();
    if (std::getline(file_, unitsLine))
    {
        // Check if this looks like a units row (has unit-like values or all quoted)
        auto unitValues = parseLine(unitsLine, delimiter_);
        bool looksLikeUnits = false;
        if (!unitValues.empty())
        {
            // Check first few values for unit-like patterns
            for (size_t i = 0; i < std::min(unitValues.size(), size_t(5)); ++i)
            {
                const auto& v = unitValues[i];
                // If it contains typical unit strings or is very short, might be units
                if (!v.empty() && (v.find('/') != std::string::npos || v.find("deg") != std::string::npos ||
                                   v.find("rpm") != std::string::npos || v.find("km") != std::string::npos ||
                                   v.find("%") != std::string::npos || v == "s" || v == "ms" || v == "V" || v == "A" ||
                                   v == "bar" || v == "g" || v == "m" || v == "#" || v.length() <= 8))
                {
                    // Could be a number - try to parse
                    std::optional<double> asNum = parseValue(v);
                    if (!asNum.has_value() || v.length() <= 3)
                    {
                        looksLikeUnits = true;
                        break;
                    }
                }
            }
        }

        if (!looksLikeUnits)
        {
            // Not a units row, seek back
            file_.seekg(posAfterHeader);
        }
        else
        {
            // Use units from this row where we don't already have them from the header
            for (size_t i = 0; i < unitValues.size() && i < units.size(); ++i)
            {
                if (units[i].empty() && !unitValues[i].empty())
                {
                    units[i] = unitValues[i];
                }
            }
            std::cout << "CsvChannelProvider: Parsed units row" << std::endl;
        }
    }

    // Create channels for each column
    for (size_t i = 0; i < headers.size(); ++i)
    {
        // Skip fields specified in skipFields_
        if (skipFields_.contains(headers[i]))
        {
            channelPtrs_.push_back(nullptr);
            continue;
        }

        std::string unit = i < units.size() ? units[i] : "";
        // Times get millisecond precision; everything else the default of 2 digits.
        const size_t digits = static_cast<int>(i) == timeColumn_ ? 3 : 2;
        auto channel = std::make_unique<data::TimeoutChannel>(headers[i], unit, 500, digits);
        channelPtrs_.push_back(channel.get());
        channels_.push_back(std::move(channel));
    }

    numColumns_ = channelPtrs_.size();

    std::cout << "CsvChannelProvider: Created " << channels_.size() << " channels" << std::endl;

    // Save position where data rows begin (for reset)
    dataStartPos_ = file_.tellg();
}

void CsvChannelProvider::allocateBuffer()
{
    rows_.resize(kChunkSize);
    for (auto& row : rows_)
    {
        row.values.resize(numColumns_);
    }
    fieldsBuf_.resize(numColumns_);
    lineBuf_.reserve(256);
}

bool CsvChannelProvider::readChunk()
{
    currentRow_ = 0;
    chunkRows_ = 0;

    if (fileExhausted_ || !file_.is_open())
    {
        return false;
    }

    while (chunkRows_ < kChunkSize && std::getline(file_, lineBuf_))
    {
        size_t start = lineBuf_.find_first_not_of(" \t\r\n");
        if (start == std::string::npos)
        {
            continue; // Skip blank lines
        }

        size_t numFields = parseLineInto(lineBuf_, delimiter_, fieldsBuf_);
        if (numFields == 0)
        {
            continue;
        }

        // Get time value
        if (static_cast<size_t>(timeColumn_) >= numFields)
        {
            continue;
        }

        auto timeVal = parseValue(fieldsBuf_[timeColumn_]);
        if (!timeVal.has_value())
        {
            continue; // Skip rows without valid time
        }

        auto& row = rows_[chunkRows_];
        row.time = timeVal.value() * timeScale_;

        // Get other values
        size_t cols = std::min(numFields, numColumns_);
        for (size_t i = 0; i < cols; ++i)
        {
            // The time column too: its channel carries the row's time as it appears in the file,
            // so a replayed log has the original's Time column.
            row.values[i] = parseValue(fieldsBuf_[i]);
        }
        // Clear remaining columns if this line had fewer fields
        for (size_t i = cols; i < numColumns_; ++i)
        {
            row.values[i] = std::nullopt;
        }

        ++chunkRows_;
    }

    if (!file_.good())
    {
        fileExhausted_ = true;
    }

    return chunkRows_ > 0;
}

std::string CsvChannelProvider::skipMetadata()
{
    std::string line;
    std::string candidateHeader;
    bool sawBlankLine = false;
    size_t maxColumns = 0;

    // Read all lines, tracking the one with the most columns after any blank line
    // The header row should have the most columns
    while (std::getline(file_, line))
    {
        size_t start = line.find_first_not_of(" \t\r\n");
        bool isBlank = (start == std::string::npos);

        if (isBlank)
        {
            sawBlankLine = true;
            continue;
        }

        char delimiter = detectDelimiter(line);
        auto parsed = parseLine(line, delimiter);

        // Check if this looks like a header row:
        // - Has many columns (more than typical metadata key-value pairs)
        // - First value starts with a letter (channel name)
        bool firstIsAlpha =
            !parsed.empty() && !parsed[0].empty() && std::isalpha(static_cast<unsigned char>(parsed[0][0]));

        if (firstIsAlpha && parsed.size() > maxColumns && parsed.size() >= 5)
        {
            maxColumns = parsed.size();
            candidateHeader = line;

            // If we've seen a blank line and this has many columns, it's likely the header
            if (sawBlankLine && parsed.size() > 10)
            {
                // Seek back to after this line and return
                return candidateHeader;
            }
        }
    }

    // If we found a candidate, seek back to the beginning and skip to after it
    if (!candidateHeader.empty())
    {
        file_.clear();
        file_.seekg(0);

        while (std::getline(file_, line))
        {
            if (line == candidateHeader)
            {
                return candidateHeader;
            }
        }
    }

    return "";
}

char CsvChannelProvider::detectDelimiter(const std::string& line)
{
    // Count occurrences of each potential delimiter
    size_t commas = std::count(line.begin(), line.end(), ',');
    size_t tabs = std::count(line.begin(), line.end(), '\t');
    size_t pipes = std::count(line.begin(), line.end(), '|');

    if (tabs > commas && tabs > pipes)
    {
        return '\t';
    }
    else if (pipes > commas && pipes > tabs)
    {
        return '|';
    }
    return ',';
}

std::vector<std::string> CsvChannelProvider::parseLine(const std::string& line, char delimiter)
{
    std::vector<std::string> result;
    std::string current;
    bool inQuotes = false;

    for (size_t i = 0; i < line.size(); ++i)
    {
        char c = line[i];

        if (c == '"')
        {
            if (inQuotes && i + 1 < line.size() && line[i + 1] == '"')
            {
                // Escaped quote
                current += '"';
                ++i;
            }
            else
            {
                inQuotes = !inQuotes;
            }
        }
        else if (c == delimiter && !inQuotes)
        {
            result.push_back(stripQuotes(current));
            current.clear();
        }
        else if (c == '\r')
        {
            // Skip carriage returns
        }
        else
        {
            current += c;
        }
    }

    result.push_back(stripQuotes(current));

    return result;
}

size_t CsvChannelProvider::parseLineInto(const std::string& line, char delimiter, std::vector<std::string>& fields)
{
    size_t fieldIdx = 0;
    bool inQuotes = false;

    // Ensure first field slot exists and is cleared
    if (fields.empty())
    {
        fields.emplace_back();
    }
    fields[0].clear();

    for (size_t i = 0; i < line.size(); ++i)
    {
        char c = line[i];

        if (c == '"')
        {
            if (inQuotes && i + 1 < line.size() && line[i + 1] == '"')
            {
                fields[fieldIdx] += '"';
                ++i;
            }
            else
            {
                inQuotes = !inQuotes;
            }
        }
        else if (c == delimiter && !inQuotes)
        {
            ++fieldIdx;
            if (fieldIdx >= fields.size())
            {
                fields.emplace_back();
            }
            fields[fieldIdx].clear();
        }
        else if (c != '\r')
        {
            fields[fieldIdx] += c;
        }
    }

    return fieldIdx + 1;
}

std::string CsvChannelProvider::stripQuotes(const std::string& s)
{
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
    {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

std::optional<double> CsvChannelProvider::parseValue(const std::string& s)
{
    if (s.empty())
    {
        return std::nullopt;
    }

    const char* begin = s.c_str();

    // Skip leading whitespace
    while (*begin == ' ' || *begin == '\t')
    {
        ++begin;
    }
    if (*begin == '\0')
    {
        return std::nullopt;
    }

    char* end = nullptr;
    double value = std::strtod(begin, &end);

    if (end == begin)
    {
        return std::nullopt;
    }

    // Skip trailing whitespace
    while (*end == ' ' || *end == '\t')
    {
        ++end;
    }

    if (*end == '\0')
    {
        return value;
    }

    return std::nullopt;
}

int CsvChannelProvider::findTimeColumn(const std::vector<std::string>& headers)
{
    // Look for common time column names
    std::vector<std::string> timeNames = {
        "Time", "time", "TIME", "Interval", "interval", "Utc", "UTC", "utc", "Timestamp", "timestamp", "t", "T"};

    for (const auto& timeName : timeNames)
    {
        for (size_t i = 0; i < headers.size(); ++i)
        {
            if (headers[i] == timeName)
            {
                // Check if time is in ms (look for common patterns)
                std::string lowerName = headers[i];
                std::transform(lowerName.begin(),
                               lowerName.end(),
                               lowerName.begin(),
                               [](unsigned char c) { return std::tolower(c); });

                if (lowerName == "interval" || lowerName == "utc")
                {
                    // These are typically in milliseconds
                    timeScale_ = 0.001;
                }
                return static_cast<int>(i);
            }
        }
    }

    // Fallback: assume first column is time
    if (!headers.empty())
    {
        return 0;
    }

    return -1;
}

} // namespace io
