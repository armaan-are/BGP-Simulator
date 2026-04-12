#include "Simulator.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "Parser.h"

namespace Simulator {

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

std::string formatASPath(const std::deque<int>& path) {
    std::string result = "\"(";
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i > 0) {
            result += ", ";
        }
        result += std::to_string(path[i]);
    }
    if (path.size() == 1) {
        result += ",";
    }
    result += ")\"";
    return result;
}

void dumpCSV(const Graph& graph, const std::string& filename) {
    std::ofstream out(filename);
    if (!out.is_open()) {
        throw std::runtime_error("Failed to open output file: " + filename);
    }

    out << "asn,prefix,as_path\n";

    std::vector<std::tuple<int, std::string, std::deque<int>>> rows;
    for (const auto& [asn, node] : graph.nodes) {
        for (const auto& [prefix, ann] : node->policy->getLocalRib()) {
            rows.emplace_back(asn, prefix, ann.as_path);
        }
    }

    std::sort(rows.begin(), rows.end(), [](const auto& left, const auto& right) {
        if (std::get<0>(left) != std::get<0>(right)) {
            return std::get<0>(left) < std::get<0>(right);
        }
        return std::get<1>(left) < std::get<1>(right);
    });

    for (const auto& [asn, prefix, path] : rows) {
        out << asn << "," << prefix << "," << formatASPath(path) << "\n";
    }
}

}
