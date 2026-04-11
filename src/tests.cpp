#include <iostream>
#include <cassert>
#include <fstream>
#include <cstdio>
#include "Graph.h"
#include "Parser.h"

// =========================
// Test 1: Basic Graph Build
// =========================
void test_basic_graph() {
    Graph g;

    g.addProviderCustomer(1, 2);
    g.addProviderCustomer(1, 3);
    g.addProviderCustomer(2, 4);
    g.addPeer(3, 4);

    // Check node existence
    assert(g.nodes.count(1));
    assert(g.nodes.count(2));
    assert(g.nodes.count(3));
    assert(g.nodes.count(4));

    // Check relationships
    assert(g.nodes[1]->customers.size() == 2);
    assert(g.nodes[2]->providers.size() == 1);
    assert(g.nodes[2]->customers.size() == 1);

    assert(g.nodes[3]->peers.size() == 1);
    assert(g.nodes[4]->peers.size() == 1);

    std::cout << "✅ test_basic_graph passed\n";
}

// =========================
// Test 2: Cycle Detection
// =========================
void test_cycle_detection() {
    Graph g;

    g.addProviderCustomer(1, 2);
    g.addProviderCustomer(2, 3);
    g.addProviderCustomer(3, 1); // cycle

    assert(g.hasCycle() == true);

    std::cout << "✅ test_cycle_detection passed\n";
}

// =========================
// Test 3: No Cycle
// =========================
void test_no_cycle() {
    Graph g;

    g.addProviderCustomer(1, 2);
    g.addProviderCustomer(2, 3);

    assert(g.hasCycle() == false);

    std::cout << "✅ test_no_cycle passed\n";
}

// =========================
// Test 4: Parser Works
// =========================
void test_parser() {
    Graph g;

    Parser::parseFile("as-relations.txt", g);

    assert(!g.nodes.empty());
    assert(g.nodes.size() == 4);
    assert(g.nodes[1]->customers.size() == 2);
    assert(g.nodes[3]->peers.size() == 1);

    std::cout << "✅ test_parser passed\n";
}

// =========================
// Test 5: Peer Symmetry
// =========================
void test_peer_symmetry() {
    Graph g;

    g.addPeer(10, 20);

    assert(g.nodes[10]->peers.size() == 1);
    assert(g.nodes[20]->peers.size() == 1);

    assert(g.nodes[10]->peers[0].lock()->asn == 20);
    assert(g.nodes[20]->peers[0].lock()->asn == 10);

    std::cout << "✅ test_peer_symmetry passed\n";
}

// =========================
// Test 6: Disconnected Graph
// =========================
void test_disconnected_graph() {
    Graph g;

    g.addProviderCustomer(1, 2);
    g.addProviderCustomer(3, 4);

    assert(g.nodes.size() == 4);

    std::cout << "✅ test_disconnected_graph passed\n";
}

// ==================================
// Test 7: CAIDA Pipe Format Parsing
// ==================================
void test_pipe_delimited_parser() {
    const char* filename = "test-caida-relations.txt";
    {
        std::ofstream out(filename);
        out << "# comment\n";
        out << "11|22|-1|bgp\n";
        out << "22|33|0|bgp\n";
    }

    Graph g;
    Parser::parseFile(filename, g);

    assert(g.nodes.size() == 3);
    assert(g.nodes[11]->customers.size() == 1);
    assert(g.nodes[22]->providers.size() == 1);
    assert(g.nodes[22]->peers.size() == 1);
    assert(g.nodes[33]->peers.size() == 1);

    std::remove(filename);

    std::cout << "✅ test_pipe_delimited_parser passed\n";
}

// =========================
// MAIN TEST RUNNER
// =========================
int main() {
    test_basic_graph();
    test_cycle_detection();
    test_no_cycle();
    test_parser();
    test_peer_symmetry();
    test_disconnected_graph();
    test_pipe_delimited_parser();

    std::cout << "\n🎉 All tests passed!\n";
    return 0;
}
