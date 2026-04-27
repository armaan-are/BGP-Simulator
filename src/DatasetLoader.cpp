#include "DatasetLoader.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

std::string trim(std::string value) {
    auto notSpace = [](unsigned char ch) { return !std::isspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

bool parseIntToken(const std::string& token, int& value) {
    const char* begin = token.data();
    const char* end = begin + token.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    return ec == std::errc() && ptr == end;
}

std::vector<std::string> splitCSVLine(const std::string& line) {
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (start <= line.size()) {
        const std::size_t comma = line.find(',', start);
        const std::size_t end = comma == std::string::npos ? line.size() : comma;
        fields.emplace_back(trim(line.substr(start, end - start)));
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }

    return fields;
}

bool isAnnouncementHeader(const std::vector<std::string>& fields) {
    if (fields.size() != 3) {
        return false;
    }

    const bool hasSupportedFirstColumn = fields[0] == "seed_asn" || fields[0] == "asn";
    return hasSupportedFirstColumn && fields[1] == "prefix" && fields[2] == "rov_invalid";
}

bool parseBool(const std::string& value) {
    if (value == "True" || value == "true" || value == "1") {
        return true;
    }
    if (value == "False" || value == "false" || value == "0") {
        return false;
    }

    throw std::runtime_error("Invalid boolean value: " + value);
}

std::string findLatestGraphFile(const fs::path& datasetDir) {
    std::vector<fs::path> candidates;
    for (const auto& entry : fs::directory_iterator(datasetDir)) {
        if (!entry.is_regular_file()) {
            continue;
        }

        const std::string filename = entry.path().filename().string();
        if (filename.starts_with("CAIDAASGraphCollector_") && entry.path().extension() == ".txt") {
            candidates.push_back(entry.path());
        }
    }

    if (candidates.empty()) {
        throw std::runtime_error("No CAIDA graph file found in dataset directory: " + datasetDir.string());
    }

    std::sort(candidates.begin(), candidates.end());
    return candidates.back().string();
}
}

DatasetPaths DatasetLoader::resolveInputs(const std::vector<std::string>& args) {
    if (args.size() == 1) {
        const fs::path datasetDir(args[0]);
        if (!fs::is_directory(datasetDir)) {
            throw std::runtime_error("Expected a dataset directory, got: " + datasetDir.string());
        }

        return {
            findLatestGraphFile(datasetDir),
            (datasetDir / "anns.csv").string(),
            (datasetDir / "rov_asns.csv").string(),
        };
    }

    if (args.size() == 3) {
        return {args[0], args[1], args[2]};
    }

    throw std::runtime_error(
        "Usage: ./simulator <dataset_dir> [output_csv]\n"
        "   or: ./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]"
    );
}

std::vector<SeedAnnouncement> DatasetLoader::loadAnnouncements(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open announcements file: " + filename);
    }

    std::string line;
    std::size_t lineNumber = 0;
    std::vector<SeedAnnouncement> announcements;

    while (std::getline(file, line)) {
        ++lineNumber;
        line = trim(line);
        if (line.empty()) {
            continue;
        }

        const auto fields = splitCSVLine(line);
        if (lineNumber == 1 && isAnnouncementHeader(fields)) {
            continue;
        }

        if (fields.size() != 3) {
            throw std::runtime_error(
                "Malformed announcements CSV line in " + filename + " at line " + std::to_string(lineNumber)
            );
        }

        int seedAsn = 0;
        if (!parseIntToken(fields[0], seedAsn)) {
            throw std::runtime_error(
                "Invalid ASN in announcements CSV file " + filename + " at line " + std::to_string(lineNumber)
            );
        }

        announcements.push_back({
            seedAsn,
            fields[1],
            parseBool(fields[2]),
        });
    }

    return announcements;
}

std::unordered_set<int> DatasetLoader::loadROVASNs(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open ROV ASN file: " + filename);
    }

    std::string line;
    std::unordered_set<int> rovAsns;

    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty()) {
            continue;
        }

        int asn = 0;
        if (!parseIntToken(line, asn)) {
            throw std::runtime_error("Invalid ASN in ROV file: " + filename);
        }
        rovAsns.insert(asn);
    }

    return rovAsns;
}

void DatasetLoader::applyROVPolicies(Graph& graph, const std::unordered_set<int>& rovAsns) {
    for (int asn : rovAsns) {
        graph.enableROV(asn);
    }
}
