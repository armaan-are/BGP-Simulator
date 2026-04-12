#include <iostream>
#include <algorithm>
#include <exception>
#include "Graph.h"
#include "DatasetLoader.h"
#include "Simulator.h"

namespace {
constexpr int EXIT_PARSE_ERROR = 1;
constexpr int EXIT_HIERARCHY_CYCLE = 2;
constexpr int EXIT_USAGE_ERROR = 3;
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

int main(int argc, char* argv[]) {
    Graph graph;
    std::string outputFile = "ribs.csv";

    try {
        if (argc < 2 || argc > 5) {
            throw std::runtime_error(
                "Usage: ./simulator <dataset_dir> [output_csv]\n"
                "   or: ./simulator <graph_file> <anns.csv> <rov_asns.csv> [output_csv]"
            );
        }

        std::vector<std::string> inputArgs;
        if (argc == 2 || argc == 3) {
            inputArgs.push_back(argv[1]);
            if (argc == 3) {
                outputFile = argv[2];
            }
        } else {
            inputArgs.assign(argv + 1, argv + 4);
            if (argc == 5) {
                outputFile = argv[4];
            }
        }

        const DatasetPaths paths = DatasetLoader::resolveInputs(inputArgs);
        graph = Simulator::buildGraph(paths);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return (argc < 2 || argc > 5) ? EXIT_USAGE_ERROR : EXIT_PARSE_ERROR;
    }

    if (graph.hasCycle()) {
        std::cerr << "Error: provider/customer cycle detected\n";
        return EXIT_HIERARCHY_CYCLE;
    }

    std::cout << "Graph built successfully!\n\n";

    printGraphSummary(graph);

    auto ranks = graph.flattenGraph();
    graph.propagate(ranks);
    Simulator::dumpCSV(graph, outputFile);

    return 0;
}
