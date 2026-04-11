#include <iostream>
#include "Graph.h"
#include "Parser.h"

void printGraph(Graph& graph) {
    for (auto& [asn, node] : graph.nodes) {
        std::cout << "AS " << asn << "\n";

        std::cout << "  Providers: ";
        for (auto& p : node->providers)
            std::cout << p->asn << " ";

        std::cout << "\n  Customers: ";
        for (auto& c : node->customers)
            std::cout << c->asn << " ";

        std::cout << "\n  Peers: ";
        for (auto& p : node->peers)
            std::cout << p->asn << " ";

        std::cout << "\n\n";
    }
}

int main() {
    Graph graph;

    Parser::parseFile("as-relations.txt", graph);

    if (graph.hasCycle()) {
        std::cerr << "Error: Cycle detected\n";
        return 1;
    }

    std::cout << "Graph built successfully!\n\n";

    printGraph(graph);

    return 0;
}