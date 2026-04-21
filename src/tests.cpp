#include <iostream>
#include <cassert>
#include <fstream>
#include <cstdio>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <algorithm>
#include <stdexcept>
#include "Graph.h"
#include "Parser.h"
#include "BGP.h"
#include "ROV.h"
#include "DatasetLoader.h"
#include "Simulator.h"

namespace {
std::vector<int> pathFromCurrentToOrigin(const Announcement& ann) {
    return std::vector<int>(ann.as_path->path.rbegin(), ann.as_path->path.rend());
}

const Announcement& requireRoute(const Policy& policy, PrefixId prefixId) {
    const Announcement* route = policy.getRoute(prefixId);
    assert(route != nullptr);
    return *route;
}
}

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
    const char* filename = "as-relations.txt";
    {
        std::ofstream out(filename);
        out << "1 2 -1\n";
        out << "1 3 -1\n";
        out << "3 4 0\n";
    }

    Graph g;
    const ParsedGraphData parsed = Parser::parseFile(filename);
    g.buildFromParsedData(parsed);
    g.finalizeTopology();

    assert(!g.nodes.empty());
    assert(g.nodes.size() == 4);
    assert(g.nodes[1]->customers.size() == 2);
    assert(g.nodes[3]->peers.size() == 1);

    std::remove(filename);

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

    assert(g.nodes[10]->peers[0]->asn == 20);
    assert(g.nodes[20]->peers[0]->asn == 10);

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
    const ParsedGraphData parsed = Parser::parseFile(filename);
    g.buildFromParsedData(parsed);
    g.finalizeTopology();

    assert(g.nodes.size() == 3);
    assert(g.nodes[11]->customers.size() == 1);
    assert(g.nodes[22]->providers.size() == 1);
    assert(g.nodes[22]->peers.size() == 1);
    assert(g.nodes[33]->peers.size() == 1);

    std::remove(filename);

    std::cout << "✅ test_pipe_delimited_parser passed\n";
}

void test_flatten_graph_ranks() {
    Graph g;

    g.addProviderCustomer(100, 200);
    g.addProviderCustomer(100, 300);
    g.addProviderCustomer(200, 400);
    g.addProviderCustomer(300, 500);

    auto ranks = g.flattenGraph();

    assert(ranks.size() == 3);
    assert(g.nodes[400]->rank == 0);
    assert(g.nodes[500]->rank == 0);
    assert(g.nodes[200]->rank == 1);
    assert(g.nodes[300]->rank == 1);
    assert(g.nodes[100]->rank == 2);

    std::cout << "✅ test_flatten_graph_ranks passed\n";
}

void test_seed_graph_stores_origin_announcement() {
    Graph g;

    g.getOrCreateAS(1);
    g.seedGraph(1, "1.2.0.0/16");
    const PrefixId prefixId = *g.findPrefixId("1.2.0.0/16");

    assert(g.nodes[1]->policy->hasRoute(prefixId));
    const Announcement& ann = requireRoute(*g.nodes[1]->policy, prefixId);
    assert(ann.next_hop_asn == 1);
    assert(ann.recv_relationship == Relationship::ORIGIN);
    assert(ann.as_path->path.size() == 1);
    assert(ann.as_path->path.back() == 1);

    std::cout << "✅ test_seed_graph_stores_origin_announcement passed\n";
}

void test_propagation_up_across_down() {
    Graph g;

    g.addProviderCustomer(10, 20);
    g.addProviderCustomer(20, 30);
    g.addProviderCustomer(10, 40);
    g.addPeer(20, 50);
    g.addProviderCustomer(50, 60);

    auto ranks = g.flattenGraph();
    g.seedGraph(30, "1.2.0.0/16");
    g.propagate(ranks);
    const PrefixId prefixId = *g.findPrefixId("1.2.0.0/16");

    assert(g.nodes[20]->policy->hasRoute(prefixId));
    assert(g.nodes[10]->policy->hasRoute(prefixId));
    assert(g.nodes[50]->policy->hasRoute(prefixId));
    assert(g.nodes[60]->policy->hasRoute(prefixId));
    assert(g.nodes[40]->policy->hasRoute(prefixId));

    const Announcement& ann20 = requireRoute(*g.nodes[20]->policy, prefixId);
    const Announcement& ann10 = requireRoute(*g.nodes[10]->policy, prefixId);
    const Announcement& ann50 = requireRoute(*g.nodes[50]->policy, prefixId);
    const Announcement& ann60 = requireRoute(*g.nodes[60]->policy, prefixId);
    const Announcement& ann40 = requireRoute(*g.nodes[40]->policy, prefixId);

    assert(ann20.next_hop_asn == 30);
    assert(ann20.recv_relationship == Relationship::CUSTOMER);
    assert((pathFromCurrentToOrigin(ann20) == std::vector<int>{20, 30}));

    assert(ann10.next_hop_asn == 20);
    assert(ann10.recv_relationship == Relationship::CUSTOMER);
    assert((pathFromCurrentToOrigin(ann10) == std::vector<int>{10, 20, 30}));

    assert(ann50.next_hop_asn == 20);
    assert(ann50.recv_relationship == Relationship::PEER);
    assert((pathFromCurrentToOrigin(ann50) == std::vector<int>{50, 20, 30}));

    assert(ann60.next_hop_asn == 50);
    assert(ann60.recv_relationship == Relationship::PROVIDER);
    assert((pathFromCurrentToOrigin(ann60) == std::vector<int>{60, 50, 20, 30}));

    assert(ann40.next_hop_asn == 10);
    assert(ann40.recv_relationship == Relationship::PROVIDER);
    assert((pathFromCurrentToOrigin(ann40) == std::vector<int>{40, 10, 20, 30}));

    std::cout << "✅ test_propagation_up_across_down passed\n";
}

void test_peer_routes_do_not_propagate_to_other_peers_or_providers() {
    Graph g;

    g.addProviderCustomer(10, 20);
    g.addPeer(20, 30);
    g.addPeer(20, 40);

    auto ranks = g.flattenGraph();
    g.seedGraph(30, "2001:db8::/32");
    g.propagate(ranks);
    const PrefixId prefixId = *g.findPrefixId("2001:db8::/32");

    assert(g.nodes[30]->policy->hasRoute(prefixId));
    assert(g.nodes[20]->policy->hasRoute(prefixId));
    assert(!g.nodes[10]->policy->hasRoute(prefixId));
    assert(!g.nodes[40]->policy->hasRoute(prefixId));

    std::cout << "✅ test_peer_routes_do_not_propagate_to_other_peers_or_providers passed\n";
}

void test_as_path_loop_is_rejected() {
    BGP bgp;

    Announcement ann;
    const std::vector<int> loopPath{10, 30, 20};
    ann.as_path = makePathData(loopPath);
    ann.next_hop_asn = 20;
    ann.recv_relationship = Relationship::CUSTOMER;

    const PrefixId prefixId = 1;
    bgp.enqueueAnnouncement(prefixId, ann);
    bgp.processReceived(10);

    assert(!bgp.hasRoute(prefixId));

    std::cout << "✅ test_as_path_loop_is_rejected passed\n";
}

void test_parser_rejects_unsupported_relationship() {
    const char* filename = "bad-relations.txt";
    {
        std::ofstream out(filename);
        out << "1|2|1|bgp\n";
    }

    bool threw = false;

    try {
        (void)Parser::parseFile(filename);
    } catch (const std::runtime_error&) {
        threw = true;
    }

    std::remove(filename);
    assert(threw);

    std::cout << "✅ test_parser_rejects_unsupported_relationship passed\n";
}

void test_rov_drops_invalid_announcements() {
    ROV rov;

    Announcement invalid;
    const std::vector<int> invalidPath{20};
    invalid.as_path = makePathData(invalidPath);
    invalid.next_hop_asn = 20;
    invalid.recv_relationship = Relationship::CUSTOMER;
    invalid.rov_invalid = true;

    Announcement valid = invalid;
    valid.next_hop_asn = 30;
    const std::vector<int> validPath{30};
    valid.as_path = makePathData(validPath);
    valid.rov_invalid = false;

    const PrefixId prefixId = 2;
    rov.enqueueAnnouncement(prefixId, invalid);
    rov.enqueueAnnouncement(prefixId, valid);
    rov.processReceived(10);

    assert(rov.hasRoute(prefixId));
    const Announcement& stored = requireRoute(rov, prefixId);
    assert(stored.next_hop_asn == 30);
    assert((pathFromCurrentToOrigin(stored) == std::vector<int>{10, 30}));

    std::cout << "✅ test_rov_drops_invalid_announcements passed\n";
}

void test_dataset_loader_reads_csv_inputs() {
    namespace fs = std::filesystem;

    const fs::path datasetDir = "tmp_dataset_case";
    fs::create_directory(datasetDir);

    {
        std::ofstream anns(datasetDir / "anns.csv");
        anns << "seed_asn,prefix,rov_invalid\n";
        anns << "25,1.2.3.0/24,True\n";
        anns << "27,1.2.0.0/16,False\n";
    }
    {
        std::ofstream rov(datasetDir / "rov_asns.csv");
        rov << "174\n27\n";
    }
    {
        std::ofstream graphOld(datasetDir / "CAIDAASGraphCollector_2025.10.15.txt");
        graphOld << "1|2|-1|bgp\n";
    }
    {
        std::ofstream graphNew(datasetDir / "CAIDAASGraphCollector_2025.10.16.txt");
        graphNew << "2|3|-1|bgp\n";
    }

    const DatasetPaths paths = DatasetLoader::resolveInputs({datasetDir.string()});
    assert(paths.graphFile.find("2025.10.16") != std::string::npos);

    const auto announcements = DatasetLoader::loadAnnouncements(paths.announcementsFile);
    assert(announcements.size() == 2);
    assert(announcements[0].seedAsn == 25);
    assert(announcements[0].prefix == "1.2.3.0/24");
    assert(announcements[0].rovInvalid == true);
    assert(announcements[1].rovInvalid == false);

    const auto rovAsns = DatasetLoader::loadROVASNs(paths.rovFile);
    assert(rovAsns.count(174) == 1);
    assert(rovAsns.count(27) == 1);

    fs::remove_all(datasetDir);

    std::cout << "✅ test_dataset_loader_reads_csv_inputs passed\n";
}

void test_dataset_loader_accepts_asn_header_alias() {
    const std::string filename = "tmp_announcements_alias.csv";

    {
        std::ofstream anns(filename);
        anns << "asn,prefix,rov_invalid\n";
        anns << "1,10.0.0.0/24,false\n";
        anns << "5,20.0.0.0/24,true\n";
    }

    const auto announcements = DatasetLoader::loadAnnouncements(filename);
    assert(announcements.size() == 2);
    assert(announcements[0].seedAsn == 1);
    assert(announcements[0].prefix == "10.0.0.0/24");
    assert(announcements[0].rovInvalid == false);
    assert(announcements[1].seedAsn == 5);
    assert(announcements[1].rovInvalid == true);

    std::remove(filename.c_str());

    std::cout << "✅ test_dataset_loader_accepts_asn_header_alias passed\n";
}

namespace {
std::vector<std::string> loadNormalizedSortedLines(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file: " + path.string());
    }

    std::vector<std::string> lines;
    std::string line;
    while (std::getline(file, line)) {
        line.erase(std::remove_if(line.begin(), line.end(), [](unsigned char ch) {
            return std::isspace(ch);
        }), line.end());
        lines.push_back(line);
    }

    std::sort(lines.begin(), lines.end());
    return lines;
}

void runDatasetRegressionCase(const std::filesystem::path& datasetDir, const std::string& outputFilename) {
    const DatasetPaths paths = DatasetLoader::resolveInputs({datasetDir.string()});
    Graph graph = Simulator::buildGraph(paths);
    assert(!graph.hasCycle());

    auto ranks = graph.flattenGraph();
    graph.propagate(ranks);

    std::filesystem::create_directories("tests");
    const std::filesystem::path outputPath = std::filesystem::path("tests") / outputFilename;
    Simulator::dumpCSV(graph, outputPath.string());

    const auto expected = loadNormalizedSortedLines(datasetDir / "ribs.csv");
    const auto actual = loadNormalizedSortedLines(outputPath);
    assert(expected == actual);

    std::filesystem::remove(outputPath);
}
}

void test_bench2_prefix_dataset_regression() {
    runDatasetRegressionCase("bench/prefix", "bench_prefix_regression.csv");
    std::cout << "✅ test_bench2_prefix_dataset_regression passed\n";
}

void test_bench2_many_dataset_regression() {
    runDatasetRegressionCase("bench/many", "bench_many_regression.csv");
    std::cout << "✅ test_bench2_many_dataset_regression passed\n";
}

void test_bench2_subprefix_dataset_regression() {
    runDatasetRegressionCase("bench/subprefix", "bench_subprefix_regression.csv");
    std::cout << "✅ test_bench2_subprefix_dataset_regression passed\n";
}

// =========================
// MAIN TEST RUNNER
// =========================
int main() {
    const auto suiteStart = std::chrono::steady_clock::now();

    test_basic_graph();
    test_cycle_detection();
    test_no_cycle();
    test_parser();
    test_peer_symmetry();
    test_disconnected_graph();
    test_pipe_delimited_parser();
    test_flatten_graph_ranks();
    test_seed_graph_stores_origin_announcement();
    test_propagation_up_across_down();
    test_peer_routes_do_not_propagate_to_other_peers_or_providers();
    test_as_path_loop_is_rejected();
    test_parser_rejects_unsupported_relationship();
    test_rov_drops_invalid_announcements();
    test_dataset_loader_reads_csv_inputs();
    test_dataset_loader_accepts_asn_header_alias();
    test_bench2_prefix_dataset_regression();
    test_bench2_many_dataset_regression();
    test_bench2_subprefix_dataset_regression();

    const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - suiteStart
    ).count();

    std::cout << "\n🎉 All tests passed!\n";
    std::cout << "Total test time: " << totalMs << " ms\n";
    return 0;
}
