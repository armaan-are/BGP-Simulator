#include "Parser.h"
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {
bool parseRelationLine(const std::string& line, int& as1, int& as2, int& relationship) {
    if (line.find('|') != std::string::npos) {
        std::stringstream ss(line);
        std::string token;

        if (!std::getline(ss, token, '|')) return false;
        as1 = std::stoi(token);

        if (!std::getline(ss, token, '|')) return false;
        as2 = std::stoi(token);

        if (!std::getline(ss, token, '|')) return false;
        relationship = std::stoi(token);

        return true;
    }

    std::stringstream ss(line);
    return static_cast<bool>(ss >> as1 >> as2 >> relationship);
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
