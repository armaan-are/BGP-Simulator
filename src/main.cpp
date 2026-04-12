#include <iostream>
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

    return 0;
}
