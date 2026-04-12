#include "Parser.h"
#include <charconv>
#include <fstream>
#include <stdexcept>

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

bool parseRelationLine(const std::string& line, int& as1, int& as2, int& relationship) {
    const char* current = line.data();
    const char* end = current + line.size();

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
}

void Parser::parseFile(const std::string& filename, Graph& graph) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open input file: " + filename);
    }

    std::string line;
    std::size_t lineNumber = 0;

    while (getline(file, line)) {
        ++lineNumber;
        if (line.empty() || line[0] == '#') continue;

        int as1 = 0;
        int as2 = 0;
        int relationship = 0;
        if (!parseRelationLine(line, as1, as2, relationship)) {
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
