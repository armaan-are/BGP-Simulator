#include <iostream>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include "Graph.h"
#include "DatasetLoader.h"
#include "Simulator.h"

namespace {
constexpr int EXIT_PARSE_ERROR = 1;
constexpr int EXIT_HIERARCHY_CYCLE = 2;
constexpr int EXIT_USAGE_ERROR = 3;

bool timingEnabled() {
    const char* value = std::getenv("SIMULATOR_TIMING");
    return value != nullptr && std::string(value) == "1";
}

void printTiming(const char* label, std::chrono::steady_clock::duration duration) {
    if (!timingEnabled()) {
        return;
    }

    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
    std::cerr << "[timing] " << label << ": " << milliseconds << " ms\n";
}

void printElapsedTime(std::chrono::steady_clock::duration duration) {
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
    std::cout << "Elapsed time: " << milliseconds << " ms\n";
}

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
    const auto totalStart = std::chrono::steady_clock::now();

    try {
        const auto buildStart = std::chrono::steady_clock::now();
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
        printTiming("build_graph", std::chrono::steady_clock::now() - buildStart);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return (argc < 2 || argc > 5) ? EXIT_USAGE_ERROR : EXIT_PARSE_ERROR;
    }

    try {
        const auto cycleStart = std::chrono::steady_clock::now();
        if (graph.hasCycle()) {
            printTiming("cycle_check", std::chrono::steady_clock::now() - cycleStart);
            std::cerr << "Error: provider/customer cycle detected\n";
            return EXIT_HIERARCHY_CYCLE;
        }
        printTiming("cycle_check", std::chrono::steady_clock::now() - cycleStart);

        std::cout << "Graph built successfully!\n\n";
        printGraphSummary(graph);

        const auto flattenStart = std::chrono::steady_clock::now();
        auto ranks = graph.flattenGraph();
        printTiming("flatten_graph", std::chrono::steady_clock::now() - flattenStart);

        const auto simulateDumpStart = std::chrono::steady_clock::now();
        Simulator::runFast(graph, ranks, outputFile);
        printTiming("simulate_dump_fast", std::chrono::steady_clock::now() - simulateDumpStart);
        const auto totalDuration = std::chrono::steady_clock::now() - totalStart;
        printTiming("total", totalDuration);
        printElapsedTime(totalDuration);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return EXIT_PARSE_ERROR;
    }

    return 0;
}
