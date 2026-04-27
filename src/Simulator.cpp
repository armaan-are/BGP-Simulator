#include "Simulator.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <exception>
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
constexpr std::size_t DENSE_PREFIX_SCAN_LIMIT = 4096;
constexpr std::size_t PREFIXES_PER_WORKER = 1;
constexpr std::size_t CSV_PREFIXES_PER_WORKER = 1;

unsigned int availableWorkerCount() {
    const unsigned int hardwareThreads = std::thread::hardware_concurrency();
    return hardwareThreads == 0 ? 1u : hardwareThreads;
}

std::size_t envSizeOrDefault(const char* name, std::size_t fallback) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return fallback;
    }

    std::size_t parsed = 0;
    const char* cursor = value;
    while (*cursor != '\0') {
        if (*cursor < '0' || *cursor > '9') {
            return fallback;
        }
        parsed = parsed * 10 + static_cast<std::size_t>(*cursor - '0');
        ++cursor;
    }
    return parsed == 0 ? fallback : parsed;
}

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

struct EncodedASN {
    std::array<char, 16> digits{};
    std::array<char, 17> csv{};
    std::uint8_t digitsSize = 0;
    std::uint8_t csvSize = 0;
};

struct TextFragment {
    const char* data = nullptr;
    std::uint32_t size = 0;
};

struct PrefixWriteRange {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::uint64_t bytes = 0;
};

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

        (void)::ftruncate(fd_, static_cast<off_t>(reservedBytes));
        (void)::lseek(fd_, 0, SEEK_SET);
    }

    int fd_ = -1;
    char* data_ = nullptr;
    std::uint64_t reservedBytes_ = 0;
    std::uint64_t bytesWritten_ = 0;
};

std::size_t countIntChars(int value);
void appendInt(std::string& buffer, int value);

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
    std::vector<AS*> nodePtrs(graph.nodes.size(), nullptr);
    for (const auto& [asn, node] : graph.nodes) {
        (void)asn;
        nodePtrs[static_cast<std::size_t>(node->denseIndex)] = node.get();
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
    for (std::size_t prefixIndex = 0; prefixIndex < simulation.prefixResults.size(); ++prefixIndex) {
        PrefixResult& result = simulation.prefixResults[prefixIndex];
        result.routes.resize(denseNodes.size());
        result.pathLinks.reserve(denseNodes.size() * 3 + seedRoutesByPrefix[prefixIndex].size());
    }
    printTiming("fast_setup", std::chrono::steady_clock::now() - setupStart);

    const std::size_t prefixesPerWorker = envSizeOrDefault("SIMULATOR_PREFIXES_PER_WORKER", PREFIXES_PER_WORKER);
    const unsigned int workerCount = std::min<unsigned int>(
        availableWorkerCount(),
        static_cast<unsigned int>((graph.prefixCount() + prefixesPerWorker - 1) / prefixesPerWorker)
    );

    const auto simulationStart = std::chrono::steady_clock::now();
    auto processPrefixRange = [&](std::size_t begin, std::size_t end) {
        std::vector<FastRoute> routesBeforePeers(denseNodes.size());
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

                    const DenseNode& node = denseNodes[static_cast<std::size_t>(nodeId)];
                    if (node.rovEnabled) {
                        for (int customerId : node.customers) {
                            const FastRoute& customerRoute = result.routes[static_cast<std::size_t>(customerId)];
                            if (!customerRoute.valid || customerRoute.rovInvalid) {
                                continue;
                            }
                            if (customerRoute.relationship != Relationship::CUSTOMER
                                && customerRoute.relationship != Relationship::ORIGIN) {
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
                    } else {
                        for (int customerId : node.customers) {
                            const FastRoute& customerRoute = result.routes[static_cast<std::size_t>(customerId)];
                            if (!customerRoute.valid) {
                                continue;
                            }
                            if (customerRoute.relationship != Relationship::CUSTOMER
                                && customerRoute.relationship != Relationship::ORIGIN) {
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
                    }

                    if (bestCandidate.valid()) {
                        result.routes[static_cast<std::size_t>(nodeId)] = materializeRoute(
                            nodeId,
                            bestCandidate,
                            nodeAsnTextLengths,
                            result.pathLinks
                        );
                    }
                }
            }

            std::memcpy(
                routesBeforePeers.data(),
                result.routes.data(),
                result.routes.size() * sizeof(FastRoute)
            );
            for (std::size_t nodeId = 0; nodeId < denseNodes.size(); ++nodeId) {
                FastRoute bestRoute = result.routes[nodeId];
                RouteCandidate bestCandidate;

                const DenseNode& node = denseNodes[nodeId];
                if (node.rovEnabled) {
                    for (int peerId : node.peers) {
                        const FastRoute& peerRoute = routesBeforePeers[static_cast<std::size_t>(peerId)];
                        if (!peerRoute.valid || peerRoute.rovInvalid) {
                            continue;
                        }
                        if (peerRoute.relationship != Relationship::CUSTOMER
                            && peerRoute.relationship != Relationship::ORIGIN) {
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
                } else {
                    for (int peerId : node.peers) {
                        const FastRoute& peerRoute = routesBeforePeers[static_cast<std::size_t>(peerId)];
                        if (!peerRoute.valid) {
                            continue;
                        }
                        if (peerRoute.relationship != Relationship::CUSTOMER
                            && peerRoute.relationship != Relationship::ORIGIN) {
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
                }

                if (bestCandidate.valid()) {
                    result.routes[nodeId] = materializeRoute(
                        static_cast<int>(nodeId),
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

                    const DenseNode& node = denseNodes[static_cast<std::size_t>(nodeId)];
                    if (node.rovEnabled) {
                        for (int providerId : node.providers) {
                            const FastRoute& providerRoute = result.routes[static_cast<std::size_t>(providerId)];
                            if (!providerRoute.valid || providerRoute.rovInvalid) {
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
                    } else {
                        for (int providerId : node.providers) {
                            const FastRoute& providerRoute = result.routes[static_cast<std::size_t>(providerId)];
                            if (!providerRoute.valid) {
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
                    }

                    if (bestCandidate.valid()) {
                        result.routes[static_cast<std::size_t>(nodeId)] = materializeRoute(
                            nodeId,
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

std::uint64_t estimateFastCSVPrefixSizes(
    const FastSimulation& simulation,
    const std::vector<EncodedASN>& encodedAsns,
    const std::vector<TextFragment>& prefixFragments,
    std::vector<std::uint64_t>& prefixSizes
) {
    prefixSizes.assign(simulation.prefixResults.size(), 0);
    std::uint64_t totalBytes = 0;

    for (std::size_t prefixIndex = 0; prefixIndex < simulation.prefixResults.size(); ++prefixIndex) {
        const PrefixResult& result = simulation.prefixResults[prefixIndex];
        const std::uint32_t prefixFragmentSize = prefixFragments[prefixIndex].size;
        std::uint64_t prefixBytes = 0;

        for (std::size_t nodeId = 0; nodeId < result.routes.size(); ++nodeId) {
            const FastRoute& route = result.routes[nodeId];
            if (!route.valid) {
                continue;
            }

            prefixBytes += encodedAsns[nodeId].csvSize;
            prefixBytes += prefixFragmentSize;
            prefixBytes += 3;
            prefixBytes += static_cast<std::uint64_t>(route.pathTextLength);
            prefixBytes += 3;
        }

        prefixSizes[prefixIndex] = prefixBytes;
        totalBytes += prefixBytes;
    }

    return totalBytes;
}

std::vector<PrefixWriteRange> buildPrefixWriteRanges(
    const std::vector<std::uint64_t>& prefixSizes,
    unsigned int workerCount
) {
    std::vector<PrefixWriteRange> ranges;
    if (prefixSizes.empty()) {
        return ranges;
    }

    const unsigned int actualWorkers = std::min<unsigned int>(workerCount, static_cast<unsigned int>(prefixSizes.size()));
    ranges.reserve(actualWorkers);

    std::uint64_t remainingBytes = 0;
    for (const std::uint64_t prefixBytes : prefixSizes) {
        remainingBytes += prefixBytes;
    }

    std::size_t nextPrefix = 0;
    for (unsigned int worker = 0; worker < actualWorkers; ++worker) {
        const unsigned int workersLeft = actualWorkers - worker;
        const std::size_t maxEnd = prefixSizes.size() - (workersLeft - 1);
        const std::uint64_t targetBytes = (remainingBytes + workersLeft - 1) / workersLeft;

        PrefixWriteRange range;
        range.begin = nextPrefix;
        while (nextPrefix < maxEnd) {
            if (nextPrefix > range.begin && range.bytes >= targetBytes) {
                break;
            }
            range.bytes += prefixSizes[nextPrefix];
            ++nextPrefix;
        }
        range.end = nextPrefix;
        remainingBytes -= range.bytes;
        ranges.push_back(range);
    }

    return ranges;
}

std::uint64_t writeFastCSVRange(
    const FastSimulation& simulation,
    const std::vector<EncodedASN>& encodedAsns,
    const std::vector<TextFragment>& prefixFragments,
    char* destination,
    std::size_t begin,
    std::size_t end
) {
    char* writeCursor = destination;

    for (std::size_t prefixIndex = begin; prefixIndex < end; ++prefixIndex) {
        const PrefixResult& result = simulation.prefixResults[prefixIndex];
        const TextFragment prefixFragment = prefixFragments[prefixIndex];
        const PathLink* const pathLinks = result.pathLinks.data();

        for (std::size_t nodeId = 0; nodeId < result.routes.size(); ++nodeId) {
            const FastRoute& route = result.routes[nodeId];
            if (!route.valid) {
                continue;
            }

            const EncodedASN& receiverAsn = encodedAsns[nodeId];
            std::memcpy(writeCursor, receiverAsn.csv.data(), receiverAsn.csvSize);
            writeCursor += receiverAsn.csvSize;
            std::memcpy(writeCursor, prefixFragment.data, prefixFragment.size);
            writeCursor += prefixFragment.size;
            *writeCursor++ = ',';
            *writeCursor++ = '"';
            *writeCursor++ = '(';

            bool first = true;
            for (int pathCursor = route.pathHead; pathCursor != -1; ) {
                const PathLink& pathLink = pathLinks[static_cast<std::size_t>(pathCursor)];
                if (!first) {
                    *writeCursor++ = ',';
                    *writeCursor++ = ' ';
                }
                first = false;
                const EncodedASN& pathAsn = encodedAsns[static_cast<std::size_t>(pathLink.nodeId)];
                std::memcpy(writeCursor, pathAsn.digits.data(), pathAsn.digitsSize);
                writeCursor += pathAsn.digitsSize;
                pathCursor = pathLink.prev;
            }

            if (route.pathLength == 1) {
                *writeCursor++ = ',';
            }
            *writeCursor++ = ')';
            *writeCursor++ = '"';
            *writeCursor++ = '\n';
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

    const auto parseStart = std::chrono::steady_clock::now();
    const ParsedGraphData parsedData = Parser::parseFile(paths.graphFile);
    printTiming("parse_graph_file", std::chrono::steady_clock::now() - parseStart);

    const auto topologyBuildStart = std::chrono::steady_clock::now();
    graph.buildFromParsedData(parsedData);
    printTiming("build_topology", std::chrono::steady_clock::now() - topologyBuildStart);

    const auto rovLoadStart = std::chrono::steady_clock::now();
    const auto rovAsns = DatasetLoader::loadROVASNs(paths.rovFile);
    printTiming("load_rov_asns", std::chrono::steady_clock::now() - rovLoadStart);

    const auto applyRovStart = std::chrono::steady_clock::now();
    DatasetLoader::applyROVPolicies(graph, rovAsns);
    printTiming("apply_rov", std::chrono::steady_clock::now() - applyRovStart);

    const auto announcementLoadStart = std::chrono::steady_clock::now();
    const auto announcements = DatasetLoader::loadAnnouncements(paths.announcementsFile);
    printTiming("load_announcements", std::chrono::steady_clock::now() - announcementLoadStart);

    const auto seedStart = std::chrono::steady_clock::now();
    for (const auto& announcement : announcements) {
        graph.seedGraph(announcement.seedAsn, announcement.prefix, announcement.rovInvalid);
    }
    printTiming("seed_announcements", std::chrono::steady_clock::now() - seedStart);

    const auto finalizeStart = std::chrono::steady_clock::now();
    graph.finalizeTopology();
    printTiming("finalize_topology", std::chrono::steady_clock::now() - finalizeStart);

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

    const unsigned int workerCount = std::min<unsigned int>(
        availableWorkerCount(),
        static_cast<unsigned int>((asns.size() + 1023) / 1024)
    );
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
    const auto encodeMetadataStart = std::chrono::steady_clock::now();
    std::vector<EncodedASN> encodedAsns(simulation.nodeAsns.size());
    for (std::size_t nodeId = 0; nodeId < simulation.nodeAsns.size(); ++nodeId) {
        EncodedASN& encoded = encodedAsns[nodeId];
        const auto [digitEnd, digitError] = std::to_chars(
            encoded.digits.data(),
            encoded.digits.data() + encoded.digits.size(),
            simulation.nodeAsns[nodeId]
        );
        if (digitError != std::errc()) {
            throw std::runtime_error("Failed to encode ASN output");
        }
        encoded.digitsSize = static_cast<std::uint8_t>(digitEnd - encoded.digits.data());
        std::memcpy(encoded.csv.data(), encoded.digits.data(), encoded.digitsSize);
        encoded.csv[encoded.digitsSize] = ',';
        encoded.csvSize = static_cast<std::uint8_t>(encoded.digitsSize + 1);
    }
    std::vector<TextFragment> prefixFragments(graph.prefixCount());
    for (PrefixId prefixId = 0; prefixId < graph.prefixCount(); ++prefixId) {
        const std::string& stored = graph.getPrefix(prefixId);
        prefixFragments[static_cast<std::size_t>(prefixId)] = {
            stored.data(),
            static_cast<std::uint32_t>(stored.size())
        };
    }
    printTiming("fast_csv_encode_metadata", std::chrono::steady_clock::now() - encodeMetadataStart);

    const std::string header = "asn,prefix,as_path\n";
    const auto estimateSizesStart = std::chrono::steady_clock::now();
    std::vector<std::uint64_t> prefixSizes;
    const std::uint64_t dataBytes = estimateFastCSVPrefixSizes(simulation, encodedAsns, prefixFragments, prefixSizes);
    const std::uint64_t totalBytes = static_cast<std::uint64_t>(header.size()) + dataBytes;
    printTiming("fast_csv_estimate_sizes", std::chrono::steady_clock::now() - estimateSizesStart);

    const auto bufferSetupStart = std::chrono::steady_clock::now();
    OutputWriter out(filename, totalBytes);
    char* output = out.data();
    std::memcpy(output, header.data(), header.size());
    out.advance(static_cast<std::uint64_t>(header.size()));
    printTiming("fast_csv_setup_output", std::chrono::steady_clock::now() - bufferSetupStart);

    const auto formatRowsStart = std::chrono::steady_clock::now();
    const std::size_t csvPrefixesPerWorker = envSizeOrDefault("SIMULATOR_CSV_PREFIXES_PER_WORKER", CSV_PREFIXES_PER_WORKER);
    const unsigned int workerCount = std::min<unsigned int>(
        availableWorkerCount(),
        static_cast<unsigned int>((graph.prefixCount() + csvPrefixesPerWorker - 1) / csvPrefixesPerWorker)
    );
    if (workerCount < 2 || graph.prefixCount() < 2) {
        const std::uint64_t bytesWritten = writeFastCSVRange(
            simulation,
            encodedAsns,
            prefixFragments,
            output + header.size(),
            0,
            graph.prefixCount()
        );
        out.advance(bytesWritten);
    } else {
        const std::vector<PrefixWriteRange> ranges = buildPrefixWriteRanges(prefixSizes, workerCount);
        std::vector<std::uint64_t> chunkOffsets(ranges.size(), 0);
        std::vector<std::uint64_t> bytesWritten(ranges.size(), 0);
        std::vector<std::thread> workers;
        workers.reserve(ranges.size() - 1);

        std::uint64_t nextOffset = static_cast<std::uint64_t>(header.size());
        for (std::size_t worker = 0; worker < ranges.size(); ++worker) {
            chunkOffsets[worker] = nextOffset;
            nextOffset += ranges[worker].bytes;
        }

        for (std::size_t worker = 1; worker < ranges.size(); ++worker) {
            workers.emplace_back([&, worker]() {
                bytesWritten[worker] = writeFastCSVRange(
                    simulation,
                    encodedAsns,
                    prefixFragments,
                    output + chunkOffsets[worker],
                    ranges[worker].begin,
                    ranges[worker].end
                );
            });
        }

        bytesWritten[0] = writeFastCSVRange(
            simulation,
            encodedAsns,
            prefixFragments,
            output + chunkOffsets[0],
            ranges[0].begin,
            ranges[0].end
        );
        for (auto& worker : workers) {
            worker.join();
        }

        for (std::size_t worker = 0; worker < ranges.size(); ++worker) {
            if (bytesWritten[worker] != ranges[worker].bytes) {
                throw std::runtime_error("Fast CSV size estimate mismatch");
            }
            out.advance(bytesWritten[worker]);
        }
    }
    printTiming("fast_csv_format_rows", std::chrono::steady_clock::now() - formatRowsStart);

    const auto flushOutputStart = std::chrono::steady_clock::now();
    out.finalize();
    printTiming("fast_csv_flush_output", std::chrono::steady_clock::now() - flushOutputStart);
    printTiming("fast_write_csv", std::chrono::steady_clock::now() - csvStart);
}

}
