#include "Simulator.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "Parser.h"

namespace Simulator {

namespace {
constexpr std::size_t OUTPUT_BUFFER_LIMIT = 4 << 20;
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
    int nodeId = 0;
    int prev = -1;
};

struct FastRoute {
    int pathHead = -1;
    int nextHopAsn = 0;
    int pathLength = 0;
    int pathTextLength = 0;
    Relationship relationship = Relationship::PROVIDER;
    bool rovInvalid = false;
    bool valid = false;
};

struct RouteCandidate {
    const FastRoute* baseRoute = nullptr;
    int nextHopAsn = 0;
    int pathLength = 0;
    Relationship relationship = Relationship::PROVIDER;

    [[nodiscard]] bool valid() const {
        return baseRoute != nullptr;
    }
};

struct PrefixResult {
    std::vector<FastRoute> routes;
    std::vector<PathLink> pathLinks;
};

struct SeedRoute {
    int nodeId = 0;
    bool rovInvalid = false;
};

struct FastSimulation {
    std::vector<int> nodeAsns;
    std::vector<PrefixResult> prefixResults;
};

std::size_t countIntChars(int value);

class OutputWriter {
public:
    OutputWriter(const std::string& filename, std::uint64_t reservedBytes)
        : fd_(::open(filename.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644)),
          reservedBytes_(reservedBytes) {
        if (fd_ == -1) {
            throw std::runtime_error("Failed to open output file: " + filename);
        }

        reserveFileSpace(reservedBytes);
        if (reservedBytes > 0) {
            data_ = static_cast<char*>(::mmap(nullptr, static_cast<std::size_t>(reservedBytes), PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0));
            if (data_ == MAP_FAILED) {
                data_ = nullptr;
                throw std::runtime_error("Failed to map output file");
            }
        }
    }

    ~OutputWriter() {
        if (data_ != nullptr) {
            ::munmap(data_, static_cast<std::size_t>(reservedBytes_));
        }
        if (fd_ != -1) {
            ::close(fd_);
        }
    }

    OutputWriter(const OutputWriter&) = delete;
    OutputWriter& operator=(const OutputWriter&) = delete;

    [[nodiscard]] char* data() {
        return data_;
    }

    void advance(std::uint64_t bytes) {
        bytesWritten_ += bytes;
        if (bytesWritten_ > reservedBytes_) {
            throw std::runtime_error("CSV output exceeded reserved file size");
        }
    }

    void finalize() {
        if (fd_ == -1) {
            return;
        }

        if (data_ != nullptr) {
            if (::munmap(data_, static_cast<std::size_t>(reservedBytes_)) == -1) {
                data_ = nullptr;
                throw std::runtime_error("Failed to unmap output file");
            }
            data_ = nullptr;
        }

        if (::ftruncate(fd_, static_cast<off_t>(bytesWritten_)) == -1) {
            throw std::runtime_error("Failed to finalize output file size");
        }

        if (::close(fd_) == -1) {
            fd_ = -1;
            throw std::runtime_error("Failed to close output file");
        }
        fd_ = -1;
    }

private:
    void reserveFileSpace(std::uint64_t reservedBytes) {
        if (reservedBytes == 0) {
            return;
        }

#ifdef __APPLE__
        fstore_t store{};
        store.fst_flags = F_ALLOCATECONTIG;
        store.fst_posmode = F_PEOFPOSMODE;
        store.fst_offset = 0;
        store.fst_length = static_cast<off_t>(reservedBytes);

        if (::fcntl(fd_, F_PREALLOCATE, &store) == -1) {
            store.fst_flags = F_ALLOCATEALL;
            (void)::fcntl(fd_, F_PREALLOCATE, &store);
        }
#endif

        (void)::ftruncate(fd_, static_cast<off_t>(reservedBytes));
        (void)::lseek(fd_, 0, SEEK_SET);
    }

    int fd_ = -1;
    char* data_ = nullptr;
    std::uint64_t reservedBytes_ = 0;
    std::uint64_t bytesWritten_ = 0;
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

bool timingEnabled() {
    const char* value = std::getenv("SIMULATOR_TIMING");
    return value != nullptr && std::string_view(value) == "1";
}

void printTiming(const char* label, std::chrono::steady_clock::duration duration) {
    if (!timingEnabled()) {
        return;
    }

    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
    std::cerr << "[timing] " << label << ": " << milliseconds << " ms\n";
}

int appendPath(std::vector<PathLink>& pathLinks, int nodeId, int prev) {
    pathLinks.push_back({nodeId, prev});
    return static_cast<int>(pathLinks.size() - 1);
}

FastRoute materializeRoute(
    int receiverNodeId,
    const DenseNode& receiver,
    const RouteCandidate& candidate,
    const std::vector<std::size_t>& nodeAsnTextLengths,
    std::vector<PathLink>& pathLinks
) {
    FastRoute extended;
    extended.valid = true;
    extended.relationship = candidate.relationship;
    extended.pathLength = candidate.pathLength;
    extended.nextHopAsn = candidate.nextHopAsn;
    extended.rovInvalid = candidate.baseRoute->rovInvalid;
    extended.pathHead = appendPath(pathLinks, receiverNodeId, candidate.baseRoute->pathHead);
    extended.pathTextLength = static_cast<int>(nodeAsnTextLengths[static_cast<std::size_t>(receiverNodeId)] + 2
        + candidate.baseRoute->pathTextLength
        - (candidate.baseRoute->pathLength == 1 ? 1 : 0));
    return extended;
}

FastSimulation simulateFastRoutes(const Graph& graph, const std::vector<std::vector<AS*>>& ranks) {
    const auto setupStart = std::chrono::steady_clock::now();
    std::vector<AS*> nodePtrs;
    nodePtrs.reserve(graph.nodes.size());
    for (const auto& [asn, node] : graph.nodes) {
        (void)asn;
        node->denseIndex = static_cast<int>(nodePtrs.size());
        nodePtrs.push_back(node.get());
    }

    std::vector<DenseNode> denseNodes(nodePtrs.size());
    for (std::size_t i = 0; i < nodePtrs.size(); ++i) {
        const AS* node = nodePtrs[i];
        DenseNode& dense = denseNodes[i];
        dense.asn = node->asn;
        dense.rovEnabled = node->rovEnabled;
        dense.providers.reserve(node->providers.size());
        dense.customers.reserve(node->customers.size());
        dense.peers.reserve(node->peers.size());

        for (const AS* provider : node->providers) {
            dense.providers.push_back(provider->denseIndex);
        }
        for (const AS* customer : node->customers) {
            dense.customers.push_back(customer->denseIndex);
        }
        for (const AS* peer : node->peers) {
            dense.peers.push_back(peer->denseIndex);
        }
    }

    std::vector<std::vector<int>> denseRanks;
    denseRanks.reserve(ranks.size());
    for (const auto& rank : ranks) {
        std::vector<int> denseRank;
        denseRank.reserve(rank.size());
        for (const AS* node : rank) {
            denseRank.push_back(node->denseIndex);
        }
        denseRanks.push_back(std::move(denseRank));
    }

    std::vector<std::vector<SeedRoute>> seedRoutesByPrefix(graph.prefixCount());
    for (std::size_t nodeIdx = 0; nodeIdx < nodePtrs.size(); ++nodeIdx) {
        const auto& prefixes = nodePtrs[nodeIdx]->policy->getActiveLocalPrefixes();
        for (const PrefixId prefixId : prefixes) {
            const Announcement* route = nodePtrs[nodeIdx]->policy->getRoute(prefixId);
            if (route == nullptr || route->recv_relationship != Relationship::ORIGIN) {
                continue;
            }
            seedRoutesByPrefix[static_cast<std::size_t>(prefixId)].push_back({
                static_cast<int>(nodeIdx),
                route->rov_invalid,
            });
        }
    }

    FastSimulation simulation;
    simulation.nodeAsns.resize(denseNodes.size());
    std::vector<std::size_t> nodeAsnTextLengths(denseNodes.size());
    for (std::size_t i = 0; i < denseNodes.size(); ++i) {
        simulation.nodeAsns[i] = denseNodes[i].asn;
        nodeAsnTextLengths[i] = countIntChars(denseNodes[i].asn);
    }
    simulation.prefixResults.resize(graph.prefixCount());
    for (PrefixResult& result : simulation.prefixResults) {
        result.routes.resize(denseNodes.size());
        result.pathLinks.reserve(denseNodes.size() * 2);
    }
    printTiming("fast_setup", std::chrono::steady_clock::now() - setupStart);

    const unsigned int workerCount = std::min<unsigned int>(
        MAX_PREFIX_WORKERS,
        std::max(1u, std::thread::hardware_concurrency() == 0 ? 1u : std::thread::hardware_concurrency())
    );

    const auto simulationStart = std::chrono::steady_clock::now();
    auto processPrefixRange = [&](std::size_t begin, std::size_t end) {
        for (std::size_t prefixIndex = begin; prefixIndex < end; ++prefixIndex) {
            PrefixResult& result = simulation.prefixResults[prefixIndex];
            const auto& seedRoutes = seedRoutesByPrefix[prefixIndex];

            for (const SeedRoute& seedRoute : seedRoutes) {
                FastRoute route;
                route.valid = true;
                route.relationship = Relationship::ORIGIN;
                route.pathLength = 1;
                route.pathTextLength = static_cast<int>(nodeAsnTextLengths[static_cast<std::size_t>(seedRoute.nodeId)] + 1);
                route.nextHopAsn = denseNodes[static_cast<std::size_t>(seedRoute.nodeId)].asn;
                route.rovInvalid = seedRoute.rovInvalid;
                route.pathHead = appendPath(result.pathLinks, seedRoute.nodeId, -1);
                result.routes[static_cast<std::size_t>(seedRoute.nodeId)] = route;
            }

            for (const auto& rank : denseRanks) {
                for (int nodeId : rank) {
                    FastRoute bestRoute = result.routes[static_cast<std::size_t>(nodeId)];
                    RouteCandidate bestCandidate;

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

                        const int candidatePathLength = customerRoute.pathLength + 1;
                        const int candidateNextHop = denseNodes[static_cast<std::size_t>(customerId)].asn;
                        if (!isBetterRoute(Relationship::CUSTOMER, candidatePathLength, candidateNextHop, bestRoute)) {
                            continue;
                        }

                        bestCandidate = {
                            &customerRoute,
                            candidateNextHop,
                            candidatePathLength,
                            Relationship::CUSTOMER,
                        };
                        bestRoute.valid = true;
                        bestRoute.relationship = Relationship::CUSTOMER;
                        bestRoute.pathLength = candidatePathLength;
                        bestRoute.nextHopAsn = candidateNextHop;
                    }

                    if (bestCandidate.valid()) {
                result.routes[static_cast<std::size_t>(nodeId)] = materializeRoute(
                            nodeId,
                            denseNodes[static_cast<std::size_t>(nodeId)],
                            bestCandidate,
                            nodeAsnTextLengths,
                            result.pathLinks
                        );
                    }
                }
            }

            const std::vector<FastRoute> routesBeforePeers = result.routes;
            for (std::size_t nodeId = 0; nodeId < denseNodes.size(); ++nodeId) {
                FastRoute bestRoute = result.routes[nodeId];
                RouteCandidate bestCandidate;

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
                    const int candidatePathLength = peerRoute.pathLength + 1;
                    const int candidateNextHop = denseNodes[static_cast<std::size_t>(peerId)].asn;
                    if (!isBetterRoute(Relationship::PEER, candidatePathLength, candidateNextHop, bestRoute)) {
                        continue;
                    }

                    bestCandidate = {
                        &peerRoute,
                        candidateNextHop,
                        candidatePathLength,
                        Relationship::PEER,
                    };
                    bestRoute.valid = true;
                    bestRoute.relationship = Relationship::PEER;
                    bestRoute.pathLength = candidatePathLength;
                    bestRoute.nextHopAsn = candidateNextHop;
                }

                if (bestCandidate.valid()) {
                    result.routes[nodeId] = materializeRoute(
                        static_cast<int>(nodeId),
                        denseNodes[nodeId],
                        bestCandidate,
                        nodeAsnTextLengths,
                        result.pathLinks
                    );
                }
            }

            for (auto rankIt = denseRanks.rbegin(); rankIt != denseRanks.rend(); ++rankIt) {
                for (int nodeId : *rankIt) {
                    FastRoute bestRoute = result.routes[static_cast<std::size_t>(nodeId)];
                    RouteCandidate bestCandidate;

                    for (int providerId : denseNodes[static_cast<std::size_t>(nodeId)].providers) {
                        const FastRoute& providerRoute = result.routes[static_cast<std::size_t>(providerId)];
                        if (!providerRoute.valid) {
                            continue;
                        }
                        if (denseNodes[static_cast<std::size_t>(nodeId)].rovEnabled && providerRoute.rovInvalid) {
                            continue;
                        }

                        const int candidatePathLength = providerRoute.pathLength + 1;
                        const int candidateNextHop = denseNodes[static_cast<std::size_t>(providerId)].asn;
                        if (!isBetterRoute(Relationship::PROVIDER, candidatePathLength, candidateNextHop, bestRoute)) {
                            continue;
                        }

                        bestCandidate = {
                            &providerRoute,
                            candidateNextHop,
                            candidatePathLength,
                            Relationship::PROVIDER,
                        };
                        bestRoute.valid = true;
                        bestRoute.relationship = Relationship::PROVIDER;
                        bestRoute.pathLength = candidatePathLength;
                        bestRoute.nextHopAsn = candidateNextHop;
                    }

                    if (bestCandidate.valid()) {
                        result.routes[static_cast<std::size_t>(nodeId)] = materializeRoute(
                            nodeId,
                            denseNodes[static_cast<std::size_t>(nodeId)],
                            bestCandidate,
                            nodeAsnTextLengths,
                            result.pathLinks
                        );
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
    printTiming("fast_simulation", std::chrono::steady_clock::now() - simulationStart);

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

std::size_t countIntChars(int value) {
    std::size_t digits = value <= 0 ? 1 : 0;
    while (value != 0) {
        value /= 10;
        ++digits;
    }
    return digits;
}

std::uint64_t estimateFastCSVSize(
    const FastSimulation& simulation,
    const std::vector<std::string>& asnFragments,
    const std::vector<std::string>& prefixFragments
) {
    std::uint64_t totalBytes = sizeof("asn,prefix,as_path\n") - 1;

    for (std::size_t prefixIndex = 0; prefixIndex < simulation.prefixResults.size(); ++prefixIndex) {
        const PrefixResult& result = simulation.prefixResults[prefixIndex];
        const std::size_t prefixFragmentSize = prefixFragments[prefixIndex].size();

        for (std::size_t nodeId = 0; nodeId < result.routes.size(); ++nodeId) {
            const FastRoute& route = result.routes[nodeId];
            if (!route.valid) {
                continue;
            }

            totalBytes += asnFragments[nodeId].size();
            totalBytes += prefixFragmentSize;
            totalBytes += static_cast<std::uint64_t>(route.pathTextLength);
            totalBytes += 3;
        }
    }

    return totalBytes;
}

std::uint64_t estimateFastCSVRangeSize(
    const FastSimulation& simulation,
    const std::vector<std::string>& asnFragments,
    const std::vector<std::string>& prefixFragments,
    std::size_t begin,
    std::size_t end
) {
    std::uint64_t totalBytes = 0;

    for (std::size_t prefixIndex = begin; prefixIndex < end; ++prefixIndex) {
        const PrefixResult& result = simulation.prefixResults[prefixIndex];
        const std::size_t prefixFragmentSize = prefixFragments[prefixIndex].size();

        for (std::size_t nodeId = 0; nodeId < result.routes.size(); ++nodeId) {
            const FastRoute& route = result.routes[nodeId];
            if (!route.valid) {
                continue;
            }

            totalBytes += asnFragments[nodeId].size();
            totalBytes += prefixFragmentSize;
            totalBytes += static_cast<std::uint64_t>(route.pathTextLength);
            totalBytes += 3;
        }
    }

    return totalBytes;
}

std::uint64_t writeFastCSVRange(
    const FastSimulation& simulation,
    const std::vector<std::string>& asnFragments,
    const std::vector<std::string>& prefixFragments,
    const std::vector<std::string>& pathAsnFragments,
    char* destination,
    std::size_t begin,
    std::size_t end
) {
    char* writeCursor = destination;

    for (std::size_t prefixIndex = begin; prefixIndex < end; ++prefixIndex) {
        const PrefixResult& result = simulation.prefixResults[prefixIndex];
        const std::string& prefixFragment = prefixFragments[prefixIndex];

        for (std::size_t nodeId = 0; nodeId < result.routes.size(); ++nodeId) {
            const FastRoute& route = result.routes[nodeId];
            if (!route.valid) {
                continue;
            }

            std::memcpy(writeCursor, asnFragments[nodeId].data(), asnFragments[nodeId].size());
            writeCursor += asnFragments[nodeId].size();
            std::memcpy(writeCursor, prefixFragment.data(), prefixFragment.size());
            writeCursor += prefixFragment.size();

            bool first = true;
            for (int pathCursor = route.pathHead; pathCursor != -1; pathCursor = result.pathLinks[static_cast<std::size_t>(pathCursor)].prev) {
                if (!first) {
                    std::memcpy(writeCursor, ", ", 2);
                    writeCursor += 2;
                }
                first = false;
                const std::string& asnText = pathAsnFragments[static_cast<std::size_t>(
                    result.pathLinks[static_cast<std::size_t>(pathCursor)].nodeId
                )];
                std::memcpy(writeCursor, asnText.data(), asnText.size());
                writeCursor += asnText.size();
            }

            if (route.pathLength == 1) {
                *writeCursor++ = ',';
            }
            std::memcpy(writeCursor, ")\"\n", 3);
            writeCursor += 3;
        }
    }

    return static_cast<std::uint64_t>(writeCursor - destination);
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
    graph.finalizeTopology();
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
    const auto simulationStart = std::chrono::steady_clock::now();
    const FastSimulation simulation = simulateFastRoutes(graph, ranks);
    printTiming("fast_simulate_routes_total", std::chrono::steady_clock::now() - simulationStart);

    const auto csvStart = std::chrono::steady_clock::now();
    std::vector<std::string> asnFragments(simulation.nodeAsns.size());
    std::vector<std::string> pathAsnFragments(simulation.nodeAsns.size());
    for (std::size_t nodeId = 0; nodeId < simulation.nodeAsns.size(); ++nodeId) {
        std::string fragment;
        fragment.reserve(16);
        appendInt(fragment, simulation.nodeAsns[nodeId]);
        pathAsnFragments[nodeId] = fragment;
        fragment += ",";
        asnFragments[nodeId] = std::move(fragment);
    }
    std::vector<std::string> prefixFragments(graph.prefixCount());
    for (PrefixId prefixId = 0; prefixId < graph.prefixCount(); ++prefixId) {
        std::string fragment;
        fragment += graph.getPrefix(prefixId);
        fragment += ",\"(";
        prefixFragments[static_cast<std::size_t>(prefixId)] = std::move(fragment);
    }

    const std::string header = "asn,prefix,as_path\n";
    const std::uint64_t totalBytes = estimateFastCSVSize(simulation, asnFragments, prefixFragments);
    OutputWriter out(filename, totalBytes);
    char* output = out.data();
    std::memcpy(output, header.data(), header.size());
    out.advance(static_cast<std::uint64_t>(header.size()));

    const unsigned int workerCount = std::min<unsigned int>(
        MAX_CSV_WORKERS,
        std::max(1u, std::thread::hardware_concurrency() == 0 ? 1u : std::thread::hardware_concurrency())
    );
    if (workerCount < 2 || graph.prefixCount() < 2) {
        const std::uint64_t bytesWritten = writeFastCSVRange(
            simulation,
            asnFragments,
            prefixFragments,
            pathAsnFragments,
            output + header.size(),
            0,
            graph.prefixCount()
        );
        out.advance(bytesWritten);
    } else {
        const std::size_t chunkSize = (graph.prefixCount() + workerCount - 1) / workerCount;
        std::vector<std::uint64_t> chunkSizes(workerCount, 0);
        std::vector<std::uint64_t> chunkOffsets(workerCount, 0);
        std::vector<std::uint64_t> bytesWritten(workerCount, 0);
        std::vector<std::thread> workers;
        workers.reserve(workerCount - 1);

        for (unsigned int worker = 0; worker < workerCount; ++worker) {
            const std::size_t begin = worker * chunkSize;
            const std::size_t end = std::min(graph.prefixCount(), begin + chunkSize);
            if (begin >= end) {
                break;
            }
            chunkSizes[worker] = estimateFastCSVRangeSize(simulation, asnFragments, prefixFragments, begin, end);
        }

        std::uint64_t nextOffset = static_cast<std::uint64_t>(header.size());
        for (unsigned int worker = 0; worker < workerCount; ++worker) {
            chunkOffsets[worker] = nextOffset;
            nextOffset += chunkSizes[worker];
        }

        for (unsigned int worker = 1; worker < workerCount; ++worker) {
            const std::size_t begin = worker * chunkSize;
            const std::size_t end = std::min(graph.prefixCount(), begin + chunkSize);
            if (begin >= end) {
                break;
            }
            workers.emplace_back([&, worker, begin, end]() {
                bytesWritten[worker] = writeFastCSVRange(
                    simulation,
                    asnFragments,
                    prefixFragments,
                    pathAsnFragments,
                    output + chunkOffsets[worker],
                    begin,
                    end
                );
            });
        }

        bytesWritten[0] = writeFastCSVRange(
            simulation,
            asnFragments,
            prefixFragments,
            pathAsnFragments,
            output + chunkOffsets[0],
            0,
            std::min(graph.prefixCount(), chunkSize)
        );
        for (auto& worker : workers) {
            worker.join();
        }

        for (unsigned int worker = 0; worker < workerCount; ++worker) {
            if (bytesWritten[worker] != chunkSizes[worker]) {
                throw std::runtime_error("Fast CSV size estimate mismatch");
            }
            out.advance(bytesWritten[worker]);
        }
    }
    out.finalize();
    printTiming("fast_write_csv", std::chrono::steady_clock::now() - csvStart);
}

}
