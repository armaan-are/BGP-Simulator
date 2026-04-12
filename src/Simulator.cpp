#include "Simulator.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Parser.h"
#include "ROV.h"

namespace Simulator {

namespace {
constexpr std::size_t OUTPUT_BUFFER_LIMIT = 1 << 20;
constexpr unsigned int MAX_CSV_WORKERS = 2;
constexpr std::size_t DENSE_PREFIX_SCAN_LIMIT = 4096;
constexpr unsigned int MAX_PREFIX_WORKERS = 2;

struct DenseNode {
    int asn = 0;
    bool rovEnabled = false;
    std::vector<int> providers;
    std::vector<int> customers;
    std::vector<int> peers;
};

struct PathLink {
    int asn = 0;
    int prev = -1;
};

struct FastRoute {
    int pathHead = -1;
    int nextHopAsn = 0;
    int pathLength = 0;
    Relationship relationship = Relationship::PROVIDER;
    bool rovInvalid = false;
    bool valid = false;
};

struct PrefixResult {
    std::vector<FastRoute> routes;
    std::vector<PathLink> pathLinks;
};

struct FastSimulation {
    std::vector<int> nodeAsns;
    std::vector<int> sortedAsnIndices;
    std::vector<PrefixId> sortedPrefixIds;
    std::vector<PrefixResult> prefixResults;
};

bool isBetterRoute(
    Relationship incomingRelationship,
    int incomingPathLength,
    int incomingNextHopAsn,
    const FastRoute& stored
) {
    if (!stored.valid) {
        return true;
    }
    if (incomingRelationship != stored.relationship) {
        return incomingRelationship > stored.relationship;
    }
    if (incomingPathLength != stored.pathLength) {
        return incomingPathLength < stored.pathLength;
    }
    return incomingNextHopAsn < stored.nextHopAsn;
}

bool pathContainsAsn(const std::vector<PathLink>& pathLinks, int head, int targetAsn) {
    for (int cursor = head; cursor != -1; cursor = pathLinks[static_cast<std::size_t>(cursor)].prev) {
        if (pathLinks[static_cast<std::size_t>(cursor)].asn == targetAsn) {
            return true;
        }
    }
    return false;
}

int appendPath(std::vector<PathLink>& pathLinks, int asn, int prev) {
    pathLinks.push_back({asn, prev});
    return static_cast<int>(pathLinks.size() - 1);
}

FastRoute makeExtendedRoute(
    const DenseNode& receiver,
    const DenseNode& sender,
    const FastRoute& baseRoute,
    Relationship receivedRelationship,
    std::vector<PathLink>& pathLinks
) {
    FastRoute extended;
    extended.valid = true;
    extended.relationship = receivedRelationship;
    extended.pathLength = baseRoute.pathLength + 1;
    extended.nextHopAsn = sender.asn;
    extended.rovInvalid = baseRoute.rovInvalid;
    extended.pathHead = appendPath(pathLinks, receiver.asn, baseRoute.pathHead);
    return extended;
}

FastSimulation simulateFastRoutes(const Graph& graph, const std::vector<std::vector<AS*>>& ranks) {
    std::vector<AS*> nodePtrs;
    nodePtrs.reserve(graph.nodes.size());
    for (const auto& [asn, node] : graph.nodes) {
        (void)asn;
        nodePtrs.push_back(node.get());
    }

    std::unordered_map<const AS*, int> nodeIndex;
    nodeIndex.reserve(nodePtrs.size());
    for (std::size_t i = 0; i < nodePtrs.size(); ++i) {
        nodeIndex.emplace(nodePtrs[i], static_cast<int>(i));
    }

    std::vector<DenseNode> denseNodes(nodePtrs.size());
    for (std::size_t i = 0; i < nodePtrs.size(); ++i) {
        const AS* node = nodePtrs[i];
        DenseNode& dense = denseNodes[i];
        dense.asn = node->asn;
        dense.rovEnabled = dynamic_cast<const ROV*>(node->policy.get()) != nullptr;
        dense.providers.reserve(node->providers.size());
        dense.customers.reserve(node->customers.size());
        dense.peers.reserve(node->peers.size());

        for (const AS* provider : node->providers) {
            dense.providers.push_back(nodeIndex.at(provider));
        }
        for (const AS* customer : node->customers) {
            dense.customers.push_back(nodeIndex.at(customer));
        }
        for (const AS* peer : node->peers) {
            dense.peers.push_back(nodeIndex.at(peer));
        }
    }

    std::vector<std::vector<int>> denseRanks;
    denseRanks.reserve(ranks.size());
    for (const auto& rank : ranks) {
        std::vector<int> denseRank;
        denseRank.reserve(rank.size());
        for (const AS* node : rank) {
            denseRank.push_back(nodeIndex.at(node));
        }
        denseRanks.push_back(std::move(denseRank));
    }

    FastSimulation simulation;
    simulation.nodeAsns.resize(denseNodes.size());
    for (std::size_t i = 0; i < denseNodes.size(); ++i) {
        simulation.nodeAsns[i] = denseNodes[i].asn;
    }
    simulation.sortedAsnIndices.resize(denseNodes.size());
    for (std::size_t i = 0; i < denseNodes.size(); ++i) {
        simulation.sortedAsnIndices[i] = static_cast<int>(i);
    }
    std::sort(simulation.sortedAsnIndices.begin(), simulation.sortedAsnIndices.end(), [&](int left, int right) {
        return denseNodes[static_cast<std::size_t>(left)].asn < denseNodes[static_cast<std::size_t>(right)].asn;
    });

    simulation.sortedPrefixIds.resize(graph.prefixCount());
    for (PrefixId prefixId = 0; prefixId < static_cast<PrefixId>(graph.prefixCount()); ++prefixId) {
        simulation.sortedPrefixIds[static_cast<std::size_t>(prefixId)] = prefixId;
    }
    std::sort(simulation.sortedPrefixIds.begin(), simulation.sortedPrefixIds.end(), [&](PrefixId left, PrefixId right) {
        return graph.getPrefix(left) < graph.getPrefix(right);
    });

    simulation.prefixResults.resize(graph.prefixCount());
    for (PrefixResult& result : simulation.prefixResults) {
        result.routes.resize(denseNodes.size());
        result.pathLinks.reserve(denseNodes.size() * 2);
    }

    const unsigned int workerCount = std::min<unsigned int>(
        MAX_PREFIX_WORKERS,
        std::max(1u, std::thread::hardware_concurrency() == 0 ? 1u : std::thread::hardware_concurrency())
    );

    auto processPrefixRange = [&](std::size_t begin, std::size_t end) {
        for (std::size_t prefixIndex = begin; prefixIndex < end; ++prefixIndex) {
            PrefixResult& result = simulation.prefixResults[prefixIndex];

            for (std::size_t nodeIdx = 0; nodeIdx < nodePtrs.size(); ++nodeIdx) {
                const Announcement* seedRoute = nodePtrs[nodeIdx]->policy->getRoute(static_cast<PrefixId>(prefixIndex));
                if (seedRoute == nullptr || seedRoute->recv_relationship != Relationship::ORIGIN) {
                    continue;
                }

                FastRoute route;
                route.valid = true;
                route.relationship = Relationship::ORIGIN;
                route.pathLength = 1;
                route.nextHopAsn = denseNodes[nodeIdx].asn;
                route.rovInvalid = seedRoute->rov_invalid;
                route.pathHead = appendPath(result.pathLinks, denseNodes[nodeIdx].asn, -1);
                result.routes[nodeIdx] = route;
            }

            for (const auto& rank : denseRanks) {
                for (int nodeId : rank) {
                    FastRoute bestRoute = result.routes[static_cast<std::size_t>(nodeId)];
                    bool updated = false;

                    for (int customerId : denseNodes[static_cast<std::size_t>(nodeId)].customers) {
                        const FastRoute& customerRoute = result.routes[static_cast<std::size_t>(customerId)];
                        if (!customerRoute.valid) {
                            continue;
                        }
                        if (customerRoute.relationship != Relationship::CUSTOMER
                            && customerRoute.relationship != Relationship::ORIGIN) {
                            continue;
                        }
                        if (denseNodes[static_cast<std::size_t>(nodeId)].rovEnabled && customerRoute.rovInvalid) {
                            continue;
                        }
                        if (pathContainsAsn(result.pathLinks, customerRoute.pathHead, denseNodes[static_cast<std::size_t>(nodeId)].asn)) {
                            continue;
                        }

                        const int candidatePathLength = customerRoute.pathLength + 1;
                        const int candidateNextHop = denseNodes[static_cast<std::size_t>(customerId)].asn;
                        if (!isBetterRoute(Relationship::CUSTOMER, candidatePathLength, candidateNextHop, bestRoute)) {
                            continue;
                        }

                        bestRoute = makeExtendedRoute(
                            denseNodes[static_cast<std::size_t>(nodeId)],
                            denseNodes[static_cast<std::size_t>(customerId)],
                            customerRoute,
                            Relationship::CUSTOMER,
                            result.pathLinks
                        );
                        updated = true;
                    }

                    if (updated) {
                        result.routes[static_cast<std::size_t>(nodeId)] = bestRoute;
                    }
                }
            }

            const std::vector<FastRoute> routesBeforePeers = result.routes;
            for (std::size_t nodeId = 0; nodeId < denseNodes.size(); ++nodeId) {
                FastRoute bestRoute = result.routes[nodeId];
                bool updated = false;

                for (int peerId : denseNodes[nodeId].peers) {
                    const FastRoute& peerRoute = routesBeforePeers[static_cast<std::size_t>(peerId)];
                    if (!peerRoute.valid) {
                        continue;
                    }
                    if (peerRoute.relationship != Relationship::CUSTOMER
                        && peerRoute.relationship != Relationship::ORIGIN) {
                        continue;
                    }
                    if (denseNodes[nodeId].rovEnabled && peerRoute.rovInvalid) {
                        continue;
                    }
                    if (pathContainsAsn(result.pathLinks, peerRoute.pathHead, denseNodes[nodeId].asn)) {
                        continue;
                    }

                    const int candidatePathLength = peerRoute.pathLength + 1;
                    const int candidateNextHop = denseNodes[static_cast<std::size_t>(peerId)].asn;
                    if (!isBetterRoute(Relationship::PEER, candidatePathLength, candidateNextHop, bestRoute)) {
                        continue;
                    }

                    bestRoute = makeExtendedRoute(
                        denseNodes[nodeId],
                        denseNodes[static_cast<std::size_t>(peerId)],
                        peerRoute,
                        Relationship::PEER,
                        result.pathLinks
                    );
                    updated = true;
                }

                if (updated) {
                    result.routes[nodeId] = bestRoute;
                }
            }

            for (auto rankIt = denseRanks.rbegin(); rankIt != denseRanks.rend(); ++rankIt) {
                for (int nodeId : *rankIt) {
                    FastRoute bestRoute = result.routes[static_cast<std::size_t>(nodeId)];
                    bool updated = false;

                    for (int providerId : denseNodes[static_cast<std::size_t>(nodeId)].providers) {
                        const FastRoute& providerRoute = result.routes[static_cast<std::size_t>(providerId)];
                        if (!providerRoute.valid) {
                            continue;
                        }
                        if (denseNodes[static_cast<std::size_t>(nodeId)].rovEnabled && providerRoute.rovInvalid) {
                            continue;
                        }
                        if (pathContainsAsn(result.pathLinks, providerRoute.pathHead, denseNodes[static_cast<std::size_t>(nodeId)].asn)) {
                            continue;
                        }

                        const int candidatePathLength = providerRoute.pathLength + 1;
                        const int candidateNextHop = denseNodes[static_cast<std::size_t>(providerId)].asn;
                        if (!isBetterRoute(Relationship::PROVIDER, candidatePathLength, candidateNextHop, bestRoute)) {
                            continue;
                        }

                        bestRoute = makeExtendedRoute(
                            denseNodes[static_cast<std::size_t>(nodeId)],
                            denseNodes[static_cast<std::size_t>(providerId)],
                            providerRoute,
                            Relationship::PROVIDER,
                            result.pathLinks
                        );
                        updated = true;
                    }

                    if (updated) {
                        result.routes[static_cast<std::size_t>(nodeId)] = bestRoute;
                    }
                }
            }
        }
    };

    if (workerCount < 2 || graph.prefixCount() < 2) {
        processPrefixRange(0, graph.prefixCount());
    } else {
        const std::size_t chunkSize = (graph.prefixCount() + workerCount - 1) / workerCount;
        std::vector<std::thread> workers;
        workers.reserve(workerCount - 1);

        for (unsigned int worker = 1; worker < workerCount; ++worker) {
            const std::size_t begin = worker * chunkSize;
            const std::size_t end = std::min(graph.prefixCount(), begin + chunkSize);
            if (begin >= end) {
                break;
            }
            workers.emplace_back([&, begin, end]() {
                processPrefixRange(begin, end);
            });
        }

        processPrefixRange(0, std::min(graph.prefixCount(), chunkSize));
        for (auto& worker : workers) {
            worker.join();
        }
    }

    return simulation;
}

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

std::string buildCSVChunk(const Graph& graph, const std::vector<int>& asns, std::size_t begin, std::size_t end) {
    std::string buffer;
    buffer.reserve(OUTPUT_BUFFER_LIMIT);
    const PrefixId densePrefixLimit = static_cast<PrefixId>(graph.prefixCount());
    const bool useDensePrefixScan = graph.prefixCount() <= DENSE_PREFIX_SCAN_LIMIT;

    for (std::size_t index = begin; index < end; ++index) {
        const int asn = asns[index];
        const auto nodeIt = graph.nodes.find(asn);
        if (nodeIt == graph.nodes.end()) {
            continue;
        }

        if (useDensePrefixScan) {
            for (PrefixId prefixId = 0; prefixId < densePrefixLimit; ++prefixId) {
                const Announcement* route = nodeIt->second->policy->getRoute(prefixId);
                if (route == nullptr) {
                    continue;
                }

                appendInt(buffer, asn);
                buffer += ",";
                buffer += graph.getPrefix(prefixId);
                buffer += ",";
                appendASPath(buffer, route->as_path->path);
                buffer += "\n";
            }
        } else {
            std::vector<PrefixId> prefixes;
            const auto& activePrefixes = nodeIt->second->policy->getActiveLocalPrefixes();
            prefixes.reserve(activePrefixes.size());
            for (const PrefixId prefixId : activePrefixes) {
                prefixes.push_back(prefixId);
            }

            std::sort(prefixes.begin(), prefixes.end());

            for (const PrefixId prefixId : prefixes) {
                const Announcement* route = nodeIt->second->policy->getRoute(prefixId);
                if (route == nullptr) {
                    continue;
                }

                appendInt(buffer, asn);
                buffer += ",";
                buffer += graph.getPrefix(prefixId);
                buffer += ",";
                appendASPath(buffer, route->as_path->path);
                buffer += "\n";
            }
        }
    }

    return buffer;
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
    graph.reservePolicyStorage();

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

    const unsigned int workerCount = std::min<unsigned int>(MAX_CSV_WORKERS, std::thread::hardware_concurrency() == 0
        ? 1
        : std::thread::hardware_concurrency());
    if (workerCount < 2 || asns.size() < 1024) {
        buffer += buildCSVChunk(graph, asns, 0, asns.size());
    } else {
        const std::size_t chunkSize = (asns.size() + workerCount - 1) / workerCount;
        std::vector<std::string> chunks(workerCount);
        std::vector<std::thread> workers;
        workers.reserve(workerCount - 1);

        for (unsigned int worker = 1; worker < workerCount; ++worker) {
            const std::size_t begin = worker * chunkSize;
            const std::size_t end = std::min(asns.size(), begin + chunkSize);
            if (begin >= end) {
                break;
            }
            workers.emplace_back([&, worker, begin, end]() {
                chunks[worker] = buildCSVChunk(graph, asns, begin, end);
            });
        }

        chunks[0] = buildCSVChunk(graph, asns, 0, std::min(asns.size(), chunkSize));
        for (auto& worker : workers) {
            worker.join();
        }

        for (std::string& chunk : chunks) {
            buffer += chunk;
            if (buffer.size() >= OUTPUT_BUFFER_LIMIT) {
                flushBuffer(out, buffer);
            }
        }
    }

    if (!buffer.empty()) {
        flushBuffer(out, buffer);
    }
}

void runFast(const Graph& graph, const std::vector<std::vector<AS*>>& ranks, const std::string& filename) {
    const FastSimulation simulation = simulateFastRoutes(graph, ranks);

    std::ofstream out(filename);
    if (!out.is_open()) {
        throw std::runtime_error("Failed to open output file: " + filename);
    }

    std::string buffer;
    buffer.reserve(OUTPUT_BUFFER_LIMIT);
    buffer += "asn,prefix,as_path\n";

    for (int nodeId : simulation.sortedAsnIndices) {
        for (const PrefixId prefixId : simulation.sortedPrefixIds) {
            const PrefixResult& result = simulation.prefixResults[static_cast<std::size_t>(prefixId)];
            const FastRoute& route = result.routes[static_cast<std::size_t>(nodeId)];
            if (!route.valid) {
                continue;
            }

            appendInt(buffer, simulation.nodeAsns[static_cast<std::size_t>(nodeId)]);
            buffer += ",";
            buffer += graph.getPrefix(prefixId);
            buffer += ",\"(";

            bool first = true;
            for (int cursor = route.pathHead; cursor != -1; cursor = result.pathLinks[static_cast<std::size_t>(cursor)].prev) {
                if (!first) {
                    buffer += ", ";
                }
                first = false;
                appendInt(buffer, result.pathLinks[static_cast<std::size_t>(cursor)].asn);
            }

            if (route.pathLength == 1) {
                buffer += ",";
            }
            buffer += ")\"\n";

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
