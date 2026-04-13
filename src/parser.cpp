#include "Parser.h"
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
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
}

void Parser::parseFile(const std::string& filename, Graph& graph) {
    const MappedFile file(filename);
    const char* cursor = file.data();
    const char* end = cursor + file.size();
    std::size_t lineNumber = 0;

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
            graph.addProviderCustomer(as1, as2);
        } else if (relationship == 0) {
            graph.addPeer(as1, as2);
        } else {
            throw std::runtime_error(
                "Unsupported relationship value in " + filename + " at line " + std::to_string(lineNumber)
            );
        }
    }
}
