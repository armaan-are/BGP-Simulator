#include <iostream>
#include <fstream>
#include <exception>
#include "Graph.h"
#include "Parser.h"

namespace {
constexpr int EXIT_PARSE_ERROR = 1;
constexpr int EXIT_HIERARCHY_CYCLE = 2;
}

void printGraphSummary(const Graph& graph) {
    std::size_t providerCustomerEdges = 0;
    std::size_t peerEdges = 0;

    for (const auto& [asn, node] : graph.nodes) {
        (void)asn;
        providerCustomerEdges += node->customers.size();
        peerEdges += node->peers.size();
    }

    std::cout << "AS count: " << graph.nodes.size() << "\n";
    std::cout << "Provider/customer edges: " << providerCustomerEdges << "\n";
    std::cout << "Peer edges: " << (peerEdges / 2) << "\n";
}

void dumpCSV(const Graph& graph, const std::string& filename) {
    std::ofstream out(filename);
    out << "asn,prefix,as_path\n";
    for (const auto& [asn, node] : graph.nodes) {
        for (const auto& [prefix, ann] : node->policy->getLocalRib()) {
            out << asn << "," << prefix << ",";
            for (std::size_t i = 0; i < ann.as_path.size(); ++i) {
                if (i > 0) out << "-";
                out << ann.as_path[i];
            }
            out << "\n";
        }
    }
}

int main() {
    Graph graph;

    try {
        Parser::parseFile("data/as_graph.txt", graph);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return EXIT_PARSE_ERROR;
    }

    if (graph.hasCycle()) {
        std::cerr << "Error: provider/customer cycle detected\n";
        return EXIT_HIERARCHY_CYCLE;
    }

    std::cout << "Graph built successfully!\n\n";

    printGraphSummary(graph);

    auto ranks = graph.flattenGraph();
    graph.seedGraph(1, "1.2.0.0/16");
    graph.propagate(ranks);
    dumpCSV(graph, "ribs.csv");

    return 0;
}