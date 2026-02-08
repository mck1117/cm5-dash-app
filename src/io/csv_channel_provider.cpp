#include "csv_channel_provider.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <sstream>

namespace io {

CsvChannelProvider::CsvChannelProvider(const std::string& filename, double skipSeconds, double rate,
                                       std::set<std::string> skipFields)
    : skipSeconds_(skipSeconds)
    , rate_(rate)
    , skipFields_(std::move(skipFields))
{
    parseFile(filename);
}

void CsvChannelProvider::reset()
{
    currentRow_ = 0;
    started_ = false;
}

std::optional<double> CsvChannelProvider::step()
{
    if (rows_.empty() || currentRow_ >= rows_.size()) {
        return std::nullopt;
    }

    const auto& row = rows_[currentRow_];

    for (size_t i = 0; i < row.values.size() && i < channelPtrs_.size(); ++i) {
        if (row.values[i].has_value() && channelPtrs_[i]) {
            channelPtrs_[i]->set(row.values[i].value());
        }
    }

    ++currentRow_;
    return row.time;
}

void CsvChannelProvider::update()
{
    if (rows_.empty() || currentRow_ >= rows_.size()) {
        return;
    }

    if (!started_) {
        startTime_ = std::chrono::steady_clock::now();
        started_ = true;
    }

    auto elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - startTime_).count();

    // Calculate playback time: apply rate scaling and skip offset
    double playbackTime = elapsed * rate_ + skipSeconds_;

    // Process all rows that should have played by now
    while (currentRow_ < rows_.size()) {
        const auto& row = rows_[currentRow_];

        if (row.time > playbackTime) {
            // Not time for this row yet
            break;
        }

        // Update channels with values from this row
        for (size_t i = 0; i < row.values.size() && i < channelPtrs_.size(); ++i) {
            if (row.values[i].has_value()) {
                channelPtrs_[i]->set(row.values[i].value());
            }
        }

        ++currentRow_;
    }
}

void CsvChannelProvider::parseFile(const std::string& filename)
{
    std::ifstream file(filename);
    if (!file.is_open()) {
        std::cerr << "CsvChannelProvider: Could not open file: " << filename << std::endl;
        return;
    }

    std::cout << "CsvChannelProvider: Loading " << filename << std::endl;

    // Skip metadata and get first data line (the header)
    std::string headerLine = skipMetadata(file);
    if (headerLine.empty()) {
        std::cerr << "CsvChannelProvider: No header found in file" << std::endl;
        return;
    }

    // Peek at first data line to detect delimiter (more reliable than header)
    std::streampos posAfterHeaderLine = file.tellg();
    std::string firstDataPeek;
    while (std::getline(file, firstDataPeek)) {
        size_t start = firstDataPeek.find_first_not_of(" \t\r\n");
        if (start != std::string::npos) {
            break;
        }
    }
    file.seekg(posAfterHeaderLine);

    // Use data line for delimiter detection since header may have embedded metadata
    char delimiter = detectDelimiter(firstDataPeek.empty() ? headerLine : firstDataPeek);

    std::vector<std::string> headers = parseLine(headerLine, delimiter);

    if (headers.empty()) {
        std::cerr << "CsvChannelProvider: No columns found in header" << std::endl;
        return;
    }

    // Check for pipe-separated header format like "Name"|"Unit"|min|max|rate
    // If found, extract just the channel names and units
    std::vector<std::string> units(headers.size());
    for (size_t i = 0; i < headers.size(); ++i) {
        auto& h = headers[i];
        size_t pipePos = h.find('|');
        if (pipePos != std::string::npos) {
            // Extract unit from second pipe-separated field
            size_t secondPipePos = h.find('|', pipePos + 1);
            if (secondPipePos != std::string::npos) {
                std::string unit = h.substr(pipePos + 1, secondPipePos - pipePos - 1);
                units[i] = stripQuotes(unit);
            }
            // Keep just the channel name (first field)
            h = stripQuotes(h.substr(0, pipePos));
        }
    }

    // Find time column
    timeColumn_ = findTimeColumn(headers);
    if (timeColumn_ < 0) {
        std::cerr << "CsvChannelProvider: No time column found" << std::endl;
        return;
    }

    std::cout << "CsvChannelProvider: Time column: " << headers[timeColumn_] << " (index " << timeColumn_ << ")" << std::endl;

    // Check if there's a units row (next non-empty line starting with a unit-like value)
    std::string unitsLine;
    std::streampos posAfterHeader = file.tellg();
    if (std::getline(file, unitsLine)) {
        // Check if this looks like a units row (has unit-like values or all quoted)
        auto unitValues = parseLine(unitsLine, delimiter);
        bool looksLikeUnits = false;
        if (!unitValues.empty()) {
            // Check first few values for unit-like patterns
            for (size_t i = 0; i < std::min(unitValues.size(), size_t(5)); ++i) {
                const auto& v = unitValues[i];
                // If it contains typical unit strings or is very short, might be units
                if (!v.empty() && (v.find('/') != std::string::npos ||
                    v.find("deg") != std::string::npos ||
                    v.find("rpm") != std::string::npos ||
                    v.find("km") != std::string::npos ||
                    v.find("%") != std::string::npos ||
                    v == "s" || v == "ms" || v == "V" || v == "A" ||
                    v == "bar" || v == "g" || v == "m" || v == "#" ||
                    v.length() <= 8)) {
                    // Could be a number - try to parse
                    std::optional<double> asNum = parseValue(v);
                    if (!asNum.has_value() || v.length() <= 3) {
                        looksLikeUnits = true;
                        break;
                    }
                }
            }
        }

        if (!looksLikeUnits) {
            // Not a units row, seek back
            file.seekg(posAfterHeader);
        } else {
            // Use units from this row where we don't already have them from the header                                                                                                                                                                                               
            for (size_t i = 0; i < unitValues.size() && i < units.size(); ++i) {                                                                                                                                                                                                        
                if (units[i].empty() && !unitValues[i].empty()) {                                                                                                                                                                                                                     
                    units[i] = unitValues[i];                                                                                                                                                                                                                                           
                }                                                                                                                                                                                                                                                                       
            }                                                                                                                                                                                                                                                                           
            std::cout << "CsvChannelProvider: Parsed units row" << std::endl; 
        }
    }

    // Skip any blank lines after header/units
    std::string line;
    while (std::getline(file, line)) {
        // Trim whitespace
        size_t start = line.find_first_not_of(" \t\r\n");
        if (start != std::string::npos) {
            break;
        }
    }

    // Create channels for each column
    for (size_t i = 0; i < headers.size(); ++i) {
        // Skip fields specified in skipFields_
        if (skipFields_.contains(headers[i])) {
            channelPtrs_.push_back(nullptr);
            continue;
        }

        std::string unit = i < units.size() ? units[i] : "";
        auto channel = std::make_unique<data::TimeoutChannel>(headers[i], unit, 500, 2);
        channelPtrs_.push_back(channel.get());
        channels_.push_back(std::move(channel));
    }

    std::cout << "CsvChannelProvider: Created " << channels_.size() << " channels" << std::endl;

    // Read data rows - first row already in 'line'
    size_t rowCount = 0;
    do {
        size_t start = line.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) {
            continue; // Skip blank lines
        }

        auto values = parseLine(line, delimiter);
        if (values.empty()) {
            continue;
        }

        Row row;

        // Get time value
        if (static_cast<size_t>(timeColumn_) < values.size()) {
            auto timeVal = parseValue(values[timeColumn_]);
            if (timeVal.has_value()) {
                row.time = timeVal.value() * timeScale_;
            } else {
                continue; // Skip rows without valid time
            }
        } else {
            continue;
        }

        // Get other values
        row.values.resize(values.size());
        for (size_t i = 0; i < values.size(); ++i) {
            if (static_cast<int>(i) != timeColumn_) {
                row.values[i] = parseValue(values[i]);
            }
        }

        rows_.push_back(std::move(row));
        ++rowCount;
    } while (std::getline(file, line));

    std::cout << "CsvChannelProvider: Loaded " << rowCount << " data rows" << std::endl;

    if (!rows_.empty()) {
        double duration = rows_.back().time - rows_.front().time;
        std::cout << "CsvChannelProvider: Duration: " << duration << " seconds" << std::endl;
    }
}

std::string CsvChannelProvider::skipMetadata(std::ifstream& file)
{
    std::string line;
    std::string candidateHeader;
    bool sawBlankLine = false;
    size_t maxColumns = 0;

    // Read all lines, tracking the one with the most columns after any blank line
    // The header row should have the most columns
    while (std::getline(file, line)) {
        size_t start = line.find_first_not_of(" \t\r\n");
        bool isBlank = (start == std::string::npos);

        if (isBlank) {
            sawBlankLine = true;
            continue;
        }

        char delimiter = detectDelimiter(line);
        auto parsed = parseLine(line, delimiter);

        // Check if this looks like a header row:
        // - Has many columns (more than typical metadata key-value pairs)
        // - First value starts with a letter (channel name)
        bool firstIsAlpha = !parsed.empty() && !parsed[0].empty() &&
            std::isalpha(static_cast<unsigned char>(parsed[0][0]));

        if (firstIsAlpha && parsed.size() > maxColumns && parsed.size() >= 5) {
            maxColumns = parsed.size();
            candidateHeader = line;

            // If we've seen a blank line and this has many columns, it's likely the header
            if (sawBlankLine && parsed.size() > 10) {
                // Seek back to after this line and return
                return candidateHeader;
            }
        }
    }

    // If we found a candidate, seek back to the beginning and skip to after it
    if (!candidateHeader.empty()) {
        file.clear();
        file.seekg(0);

        while (std::getline(file, line)) {
            if (line == candidateHeader) {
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

    if (tabs > commas && tabs > pipes) {
        return '\t';
    } else if (pipes > commas && pipes > tabs) {
        return '|';
    }
    return ',';
}

std::vector<std::string> CsvChannelProvider::parseLine(const std::string& line, char delimiter)
{
    std::vector<std::string> result;
    std::string current;
    bool inQuotes = false;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];

        if (c == '"') {
            if (inQuotes && i + 1 < line.size() && line[i + 1] == '"') {
                // Escaped quote
                current += '"';
                ++i;
            } else {
                inQuotes = !inQuotes;
            }
        } else if (c == delimiter && !inQuotes) {
            result.push_back(stripQuotes(current));
            current.clear();
        } else if (c == '\r') {
            // Skip carriage returns
        } else {
            current += c;
        }
    }

    result.push_back(stripQuotes(current));

    return result;
}

std::string CsvChannelProvider::stripQuotes(const std::string& s)
{
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

std::optional<double> CsvChannelProvider::parseValue(const std::string& s)
{
    if (s.empty()) {
        return std::nullopt;
    }

    // Trim whitespace
    size_t start = s.find_first_not_of(" \t");
    size_t end = s.find_last_not_of(" \t");
    if (start == std::string::npos) {
        return std::nullopt;
    }
    std::string trimmed = s.substr(start, end - start + 1);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    try {
        size_t pos;
        double value = std::stod(trimmed, &pos);
        if (pos == trimmed.size()) {
            return value;
        }
    } catch (...) {
        // Not a valid number
    }

    return std::nullopt;
}

int CsvChannelProvider::findTimeColumn(const std::vector<std::string>& headers)
{
    // Look for common time column names
    std::vector<std::string> timeNames = {
        "Time", "time", "TIME",
        "Interval", "interval",
        "Utc", "UTC", "utc",
        "Timestamp", "timestamp",
        "t", "T"
    };

    for (const auto& timeName : timeNames) {
        for (size_t i = 0; i < headers.size(); ++i) {
            if (headers[i] == timeName) {
                // Check if time is in ms (look for common patterns)
                std::string lowerName = headers[i];
                std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                    [](unsigned char c) { return std::tolower(c); });

                if (lowerName == "interval" || lowerName == "utc") {
                    // These are typically in milliseconds
                    timeScale_ = 0.001;
                }
                return static_cast<int>(i);
            }
        }
    }

    // Fallback: assume first column is time
    if (!headers.empty()) {
        return 0;
    }

    return -1;
}

} // namespace io
