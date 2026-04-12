#include "Simulator.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "Parser.h"

namespace Simulator {

namespace {
constexpr std::size_t OUTPUT_BUFFER_LIMIT = 1 << 20;

void appendInt(std::string& buffer, int value) {
    char digits[32];
    const auto [ptr, ec] = std::to_chars(std::begin(digits), std::end(digits), value);
    if (ec != std::errc()) {
        throw std::runtime_error("Failed to format integer output");
    }
    buffer.append(digits, ptr);
}

void appendASPath(std::string& buffer, const std::vector<int>& path) {
    buffer += "\"(";
    for (std::size_t i = path.size(); i > 0; --i) {
        if (i != path.size()) {
            buffer += ", ";
        }
        appendInt(buffer, path[i - 1]);
    }
    if (path.size() == 1) {
        buffer += ",";
    }
    buffer += ")\"";
}

void flushBuffer(std::ofstream& out, std::string& buffer) {
    out.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    buffer.clear();
}
}

Graph buildGraph(const DatasetPaths& paths) {
    Graph graph;

    Parser::parseFile(paths.graphFile, graph);
    DatasetLoader::applyROVPolicies(graph, DatasetLoader::loadROVASNs(paths.rovFile));

    const auto announcements = DatasetLoader::loadAnnouncements(paths.announcementsFile);
    for (const auto& announcement : announcements) {
        graph.seedGraph(announcement.seedAsn, announcement.prefix, announcement.rovInvalid);
    }

    return graph;
}

void dumpCSV(const Graph& graph, const std::string& filename) {
    std::ofstream out(filename);
    if (!out.is_open()) {
        throw std::runtime_error("Failed to open output file: " + filename);
    }

    std::string buffer;
    buffer.reserve(OUTPUT_BUFFER_LIMIT);
    buffer += "asn,prefix,as_path\n";

    std::vector<int> asns;
    asns.reserve(graph.nodes.size());
    for (const auto& [asn, node] : graph.nodes) {
        (void)node;
        asns.push_back(asn);
    }

    std::sort(asns.begin(), asns.end());

    for (int asn : asns) {
        const auto nodeIt = graph.nodes.find(asn);
        if (nodeIt == graph.nodes.end()) {
            continue;
        }

        const LocalRib& rib = nodeIt->second->policy->getLocalRib();
        std::vector<const LocalRib::value_type*> rows;
        rows.reserve(rib.size());
        for (const auto& entry : rib) {
            rows.push_back(&entry);
        }

        std::sort(rows.begin(), rows.end(), [](const auto* left, const auto* right) {
            return left->first < right->first;
        });

        for (const auto* row : rows) {
            appendInt(buffer, asn);
            buffer += ",";
            buffer += graph.getPrefix(row->first);
            buffer += ",";
            appendASPath(buffer, row->second.as_path);
            buffer += "\n";

            if (buffer.size() >= OUTPUT_BUFFER_LIMIT) {
                flushBuffer(out, buffer);
            }
        }
    }

    if (!buffer.empty()) {
        flushBuffer(out, buffer);
    }
}

}
