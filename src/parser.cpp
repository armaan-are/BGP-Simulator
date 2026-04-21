#include "Parser.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <fcntl.h>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr std::size_t PARALLEL_PARSE_MIN_BYTES = 4 << 20;
constexpr std::size_t PARSE_BYTES_PER_WORKER = 4 << 20;

unsigned int availableWorkerCount() {
    const unsigned int hardwareThreads = std::thread::hardware_concurrency();
    return hardwareThreads == 0 ? 1u : hardwareThreads;
}

std::size_t envSizeOrDefault(const char* name, std::size_t fallback) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return fallback;
    }

    std::size_t parsed = 0;
    const char* cursor = value;
    while (*cursor != '\0') {
        if (*cursor < '0' || *cursor > '9') {
            return fallback;
        }
        parsed = parsed * 10 + static_cast<std::size_t>(*cursor - '0');
        ++cursor;
    }
    return parsed == 0 ? fallback : parsed;
}

struct ParseChunk {
    const char* begin = nullptr;
    const char* end = nullptr;
    std::size_t startingLineNumber = 0;
};

bool parseIntToken(const char*& current, const char* end, int& value) {
    while (current < end && (*current == ' ' || *current == '\t')) {
        ++current;
    }

    const char* tokenStart = current;
    while (current < end && *current != ' ' && *current != '\t' && *current != '|') {
        ++current;
    }

    if (tokenStart == current) {
        return false;
    }

    const auto [ptr, ec] = std::from_chars(tokenStart, current, value);
    return ec == std::errc() && ptr == current;
}

bool parseRelationLine(const char* current, const char* end, int& as1, int& as2, int& relationship) {

    if (!parseIntToken(current, end, as1)) {
        return false;
    }
    if (current >= end) {
        return false;
    }

    if (*current == '|') {
        ++current;
        if (!parseIntToken(current, end, as2) || current >= end || *current != '|') {
            return false;
        }
        ++current;
        if (!parseIntToken(current, end, relationship)) {
            return false;
        }
        return true;
    }

    if (!parseIntToken(current, end, as2)) {
        return false;
    }
    if (!parseIntToken(current, end, relationship)) {
        return false;
    }
    return true;
}

class MappedFile {
public:
    explicit MappedFile(const std::string& filename) : fd_(::open(filename.c_str(), O_RDONLY)) {
        if (fd_ == -1) {
            throw std::runtime_error("Failed to open input file: " + filename);
        }
        if (::fstat(fd_, &stat_) == -1) {
            throw std::runtime_error("Failed to stat input file: " + filename);
        }
        if (stat_.st_size == 0) {
            return;
        }

        data_ = static_cast<const char*>(::mmap(nullptr, static_cast<std::size_t>(stat_.st_size), PROT_READ, MAP_PRIVATE, fd_, 0));
        if (data_ == MAP_FAILED) {
            data_ = nullptr;
            throw std::runtime_error("Failed to map input file: " + filename);
        }
    }

    ~MappedFile() {
        if (data_ != nullptr) {
            ::munmap(const_cast<char*>(data_), static_cast<std::size_t>(stat_.st_size));
        }
        if (fd_ != -1) {
            ::close(fd_);
        }
    }

    [[nodiscard]] const char* data() const {
        return data_;
    }

    [[nodiscard]] std::size_t size() const {
        return static_cast<std::size_t>(stat_.st_size);
    }

private:
    int fd_ = -1;
    struct stat stat_{};
    const char* data_ = nullptr;
};

ParsedGraphData parseRange(
    const std::string& filename,
    const char* begin,
    const char* end,
    std::size_t startingLineNumber
) {
    ParsedGraphData parsedData;
    parsedData.providerCustomerEdges.reserve(120000);
    parsedData.peerEdges.reserve(240000);

    const char* cursor = begin;
    std::size_t lineNumber = startingLineNumber;

    while (cursor < end) {
        ++lineNumber;
        const char* lineStart = cursor;
        const void* newlinePtr = std::memchr(cursor, '\n', static_cast<std::size_t>(end - cursor));
        const char* lineEnd = newlinePtr == nullptr ? end : static_cast<const char*>(newlinePtr);
        cursor = newlinePtr == nullptr ? end : lineEnd + 1;

        if (lineEnd > lineStart && lineEnd[-1] == '\r') {
            --lineEnd;
        }

        while (lineStart < lineEnd && (*lineStart == ' ' || *lineStart == '\t')) {
            ++lineStart;
        }
        if (lineStart == lineEnd || *lineStart == '#') {
            continue;
        }

        int as1 = 0;
        int as2 = 0;
        int relationship = 0;
        if (!parseRelationLine(lineStart, lineEnd, as1, as2, relationship)) {
            throw std::runtime_error(
                "Malformed relationship line in " + filename + " at line " + std::to_string(lineNumber)
            );
        }

        if (relationship == -1) {
            parsedData.providerCustomerEdges.push_back({as1, as2});
        } else if (relationship == 0) {
            parsedData.peerEdges.push_back({as1, as2});
        } else {
            throw std::runtime_error(
                "Unsupported relationship value in " + filename + " at line " + std::to_string(lineNumber)
            );
        }

        parsedData.maxAsn = std::max(parsedData.maxAsn, std::max(as1, as2));
    }

    return parsedData;
}

std::vector<ParseChunk> buildParseChunks(const char* begin, const char* end, unsigned int workerCount) {
    std::vector<const char*> boundaries;
    boundaries.reserve(static_cast<std::size_t>(workerCount) + 1);
    boundaries.push_back(begin);

    const std::size_t size = static_cast<std::size_t>(end - begin);
    for (unsigned int worker = 1; worker < workerCount; ++worker) {
        const char* split = begin + ((size * worker) / workerCount);
        while (split < end && *split != '\n') {
            ++split;
        }
        if (split < end) {
            ++split;
        }
        if (split <= boundaries.back() || split >= end) {
            continue;
        }
        boundaries.push_back(split);
    }
    boundaries.push_back(end);

    std::vector<ParseChunk> chunks;
    chunks.reserve(boundaries.size() - 1);
    std::size_t startingLineNumber = 0;
    for (std::size_t index = 0; index + 1 < boundaries.size(); ++index) {
        chunks.push_back({boundaries[index], boundaries[index + 1], startingLineNumber});
        startingLineNumber += static_cast<std::size_t>(std::count(boundaries[index], boundaries[index + 1], '\n'));
    }
    return chunks;
}
}

ParsedGraphData Parser::parseFile(const std::string& filename) {
    const MappedFile file(filename);
    if (file.size() == 0) {
        return {};
    }
    const char* begin = file.data();
    const char* end = begin + file.size();

    const std::size_t parseBytesPerWorker = envSizeOrDefault("SIMULATOR_PARSE_BYTES_PER_WORKER", PARSE_BYTES_PER_WORKER);
    const std::size_t parallelParseMinBytes = envSizeOrDefault("SIMULATOR_PARALLEL_PARSE_MIN_BYTES", PARALLEL_PARSE_MIN_BYTES);
    const unsigned int workerCount = std::min<unsigned int>(
        availableWorkerCount(),
        static_cast<unsigned int>((file.size() + parseBytesPerWorker - 1) / parseBytesPerWorker)
    );
    if (workerCount < 2 || file.size() < parallelParseMinBytes) {
        return parseRange(filename, begin, end, 0);
    }

    const std::vector<ParseChunk> chunks = buildParseChunks(begin, end, workerCount);
    if (chunks.size() < 2) {
        return parseRange(filename, begin, end, 0);
    }

    std::vector<ParsedGraphData> partialResults(chunks.size());
    std::vector<std::exception_ptr> workerErrors(chunks.size());
    std::vector<std::thread> workers;
    workers.reserve(chunks.size() - 1);

    for (std::size_t index = 1; index < chunks.size(); ++index) {
        workers.emplace_back([&, index]() {
            try {
                partialResults[index] = parseRange(
                    filename,
                    chunks[index].begin,
                    chunks[index].end,
                    chunks[index].startingLineNumber
                );
            } catch (...) {
                workerErrors[index] = std::current_exception();
            }
        });
    }

    partialResults[0] = parseRange(
        filename,
        chunks[0].begin,
        chunks[0].end,
        chunks[0].startingLineNumber
    );

    for (auto& worker : workers) {
        worker.join();
    }
    for (const std::exception_ptr& workerError : workerErrors) {
        if (workerError != nullptr) {
            std::rethrow_exception(workerError);
        }
    }

    ParsedGraphData merged;
    std::size_t providerCustomerTotal = 0;
    std::size_t peerTotal = 0;
    for (const ParsedGraphData& partial : partialResults) {
        providerCustomerTotal += partial.providerCustomerEdges.size();
        peerTotal += partial.peerEdges.size();
        merged.maxAsn = std::max(merged.maxAsn, partial.maxAsn);
    }
    merged.providerCustomerEdges.reserve(providerCustomerTotal);
    merged.peerEdges.reserve(peerTotal);

    for (ParsedGraphData& partial : partialResults) {
        merged.providerCustomerEdges.insert(
            merged.providerCustomerEdges.end(),
            std::make_move_iterator(partial.providerCustomerEdges.begin()),
            std::make_move_iterator(partial.providerCustomerEdges.end())
        );
        merged.peerEdges.insert(
            merged.peerEdges.end(),
            std::make_move_iterator(partial.peerEdges.begin()),
            std::make_move_iterator(partial.peerEdges.end())
        );
    }

    return merged;
}
