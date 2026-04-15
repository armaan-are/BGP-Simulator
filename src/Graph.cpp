#include "Graph.h"
#include "Parser.h"
#include <algorithm>
#include <cstdint>
#include <queue>
#include <thread>
#include <vector>

namespace {
constexpr std::size_t PARALLEL_MIN_WORK_ITEMS = 512;

unsigned int availableWorkerCount() {
    const unsigned int hardwareThreads = std::thread::hardware_concurrency();
    return hardwareThreads == 0 ? 1u : hardwareThreads;
}

template <typename NodePtrCollection, typename Func>
void parallelForNodes(const NodePtrCollection& nodes, Func&& func) {
    const std::size_t count = nodes.size();
    if (count < PARALLEL_MIN_WORK_ITEMS) {
        for (AS* node : nodes) {
            func(node);
        }
        return;
    }

    const unsigned int workerCount = std::min<unsigned int>(
        availableWorkerCount(),
        static_cast<unsigned int>((count + PARALLEL_MIN_WORK_ITEMS - 1) / PARALLEL_MIN_WORK_ITEMS)
    );
    if (workerCount < 2) {
        for (AS* node : nodes) {
            func(node);
        }
        return;
    }

    std::vector<std::thread> workers;
    workers.reserve(workerCount - 1);

    const std::size_t chunkSize = (count + workerCount - 1) / workerCount;
    for (unsigned int worker = 1; worker < workerCount; ++worker) {
        const std::size_t begin = worker * chunkSize;
        if (begin >= count) {
            break;
        }
        const std::size_t end = std::min(count, begin + chunkSize);
        workers.emplace_back([&, begin, end]() {
            for (std::size_t i = begin; i < end; ++i) {
                func(nodes[i]);
            }
        });
    }

    const std::size_t mainEnd = std::min(count, chunkSize);
    for (std::size_t i = 0; i < mainEnd; ++i) {
        func(nodes[i]);
    }

    for (auto& worker : workers) {
        worker.join();
    }
}
}

Graph::Graph() {
    nodes.reserve(131072);
    directAsnIndex.resize(300000, nullptr);
    prefixToId.reserve(64);
    idToPrefix.reserve(64);
}

AS* Graph::getOrCreateAS(int asn) {
    denseTopologyCacheValid_ = false;
    if (asn >= 0) {
        const std::size_t index = static_cast<std::size_t>(asn);
        if (index >= directAsnIndex.size()) {
            directAsnIndex.resize(std::max(directAsnIndex.size() * 2, index + 1), nullptr);
        } else if (directAsnIndex[index] != nullptr) {
            return directAsnIndex[index];
        }
    }

    auto [it, inserted] = nodes.try_emplace(asn, nullptr);
    if (inserted) {
        it->second = std::make_unique<AS>(asn);
    }
    if (asn >= 0) {
        directAsnIndex[static_cast<std::size_t>(asn)] = it->second.get();
    }
    return it->second.get();
}

void Graph::addProviderCustomer(int provider, int customer) {
    AS* p = getOrCreateAS(provider);
    AS* c = getOrCreateAS(customer);

    p->customers.push_back(c);
    c->providers.push_back(p);
}

void Graph::addPeer(int as1, int as2) {
    AS* a = getOrCreateAS(as1);
    AS* b = getOrCreateAS(as2);

    a->peers.push_back(b);
    b->peers.push_back(a);
}

void Graph::enableROV(int asn) {
    getOrCreateAS(asn)->enableROV();
}

namespace {
bool exportToProviderOrPeer(const Announcement& announcement) {
    return announcement.recv_relationship == Relationship::CUSTOMER
        || announcement.recv_relationship == Relationship::ORIGIN;
}

void exportSelectedAnnouncements(
    const AS* source,
    const std::vector<PrefixId>& prefixes,
    const std::vector<AS*>& neighbors,
    Relationship relationshipSeenByNeighbor,
    bool (*shouldExport)(const Announcement&)
) {
    if (prefixes.empty() || neighbors.empty()) {
        return;
    }

    for (AS* neighbor : neighbors) {
        for (const PrefixId prefix : prefixes) {
            const Announcement* announcement = source->policy->getRoute(prefix);
            if (announcement == nullptr) {
                continue;
            }
            if (!shouldExport(*announcement)) {
                continue;
            }

            Announcement forwarded = *announcement;
            forwarded.next_hop_asn = source->asn;
            forwarded.recv_relationship = relationshipSeenByNeighbor;
            neighbor->policy->enqueueAnnouncement(prefix, std::move(forwarded));
        }
    }
}

bool alwaysExport(const Announcement&) {
    return true;
}
}

PrefixId Graph::getOrCreatePrefixId(const std::string& prefix) {
    auto [it, inserted] = prefixToId.try_emplace(prefix, static_cast<PrefixId>(idToPrefix.size()));
    if (inserted) {
        idToPrefix.push_back(prefix);
    }
    return it->second;
}

std::optional<PrefixId> Graph::findPrefixId(const std::string& prefix) const {
    const auto it = prefixToId.find(prefix);
    if (it == prefixToId.end()) {
        return std::nullopt;
    }
    return it->second;
}

const std::string& Graph::getPrefix(PrefixId prefixId) const {
    return idToPrefix.at(static_cast<std::size_t>(prefixId));
}

std::size_t Graph::prefixCount() const {
    return idToPrefix.size();
}

std::size_t Graph::providerCustomerEdgeCount() const {
    return providerCustomerEdgeCount_;
}

std::size_t Graph::peerEdgeCount() const {
    return peerEdgeCount_;
}

void Graph::reservePolicyStorage() {
    const std::size_t prefixes = prefixCount();
    std::vector<AS*> allNodes;
    allNodes.reserve(nodes.size());
    for (const auto& [asn, node] : nodes) {
        (void)asn;
        allNodes.push_back(node.get());
    }

    parallelForNodes(allNodes, [prefixes](AS* node) {
        node->policy->reserveForPrefixes(prefixes);
    });
}

namespace {
void sortAndDeduplicateNeighbors(std::vector<AS*>& neighbors) {
    std::sort(neighbors.begin(), neighbors.end(), [](const AS* left, const AS* right) {
        return left->asn < right->asn;
    });
    neighbors.erase(std::unique(neighbors.begin(), neighbors.end()), neighbors.end());
}

bool buildHierarchyRanks(
    const std::unordered_map<int, std::unique_ptr<AS>>& nodes,
    std::vector<std::vector<AS*>>* ranks,
    std::vector<AS*>* denseNodeOrder,
    std::vector<DenseGraphNode>* denseTopology
) {
    std::vector<AS*> allNodes;
    allNodes.reserve(nodes.size());
    for (const auto& [asn, node] : nodes) {
        (void)asn;
        node->rank = -1;
        node->denseIndex = static_cast<int>(allNodes.size());
        allNodes.push_back(node.get());
    }

    std::vector<std::size_t> pendingCustomers(allNodes.size(), 0);
    std::vector<AS*> queue;
    queue.reserve(allNodes.size());
    for (AS* node : allNodes) {
        pendingCustomers[static_cast<std::size_t>(node->denseIndex)] = node->customers.size();
        if (node->customers.empty()) {
            node->rank = 0;
            queue.push_back(node);
        }
    }

    int maxRank = 0;
    std::size_t queueIndex = 0;
    while (queueIndex < queue.size()) {
        AS* node = queue[queueIndex++];

        for (AS* provider : node->providers) {
            if (node->rank + 1 > provider->rank) {
                provider->rank = node->rank + 1;
                maxRank = std::max(maxRank, provider->rank);
            }

            std::size_t& remainingCustomers = pendingCustomers[static_cast<std::size_t>(provider->denseIndex)];
            if (remainingCustomers == 0) {
                continue;
            }
            --remainingCustomers;
            if (remainingCustomers == 0) {
                queue.push_back(provider);
            }
        }
    }

    if (queue.size() != allNodes.size()) {
        return false;
    }

    if (denseNodeOrder != nullptr) {
        *denseNodeOrder = allNodes;
    }
    if (denseTopology != nullptr) {
        denseTopology->assign(allNodes.size(), {});
        for (std::size_t nodeIndex = 0; nodeIndex < allNodes.size(); ++nodeIndex) {
            const AS* node = allNodes[nodeIndex];
            DenseGraphNode& denseNode = (*denseTopology)[nodeIndex];
            denseNode.asn = node->asn;
            denseNode.rovEnabled = node->rovEnabled;
            denseNode.providers.reserve(node->providers.size());
            denseNode.customers.reserve(node->customers.size());
            denseNode.peers.reserve(node->peers.size());
        }

        for (std::size_t nodeIndex = 0; nodeIndex < allNodes.size(); ++nodeIndex) {
            const AS* node = allNodes[nodeIndex];
            DenseGraphNode& denseNode = (*denseTopology)[nodeIndex];
            for (const AS* provider : node->providers) {
                denseNode.providers.push_back(provider->denseIndex);
            }
            for (const AS* customer : node->customers) {
                denseNode.customers.push_back(customer->denseIndex);
            }
            for (const AS* peer : node->peers) {
                denseNode.peers.push_back(peer->denseIndex);
            }
        }
    }

    if (ranks == nullptr) {
        return true;
    }

    ranks->assign(static_cast<std::size_t>(maxRank + 1), {});
    for (auto& rankNodes : *ranks) {
        rankNodes.reserve(allNodes.size() / std::max<std::size_t>(1, ranks->size()));
    }
    for (AS* node : allNodes) {
        (*ranks)[static_cast<std::size_t>(node->rank)].push_back(node);
    }
    return true;
}
}

void Graph::finalizeTopology() {
    denseTopologyCacheValid_ = false;
    std::vector<AS*> allNodes;
    allNodes.reserve(nodes.size());
    for (const auto& [asn, node] : nodes) {
        (void)asn;
        allNodes.push_back(node.get());
    }

    parallelForNodes(allNodes, [](AS* node) {
        sortAndDeduplicateNeighbors(node->providers);
        sortAndDeduplicateNeighbors(node->customers);
        sortAndDeduplicateNeighbors(node->peers);
    });

    providerCustomerEdgeCount_ = 0;
    peerEdgeCount_ = 0;
    for (AS* node : allNodes) {
        providerCustomerEdgeCount_ += node->customers.size();
        peerEdgeCount_ += node->peers.size();
    }
    peerEdgeCount_ /= 2;
}

void Graph::buildFromParsedData(const ParsedGraphData& parsedData) {
    denseTopologyCacheValid_ = false;
    const std::size_t asnCount = static_cast<std::size_t>(std::max(parsedData.maxAsn, 0)) + 1;
    if (asnCount > directAsnIndex.size()) {
        directAsnIndex.resize(asnCount, nullptr);
    }

    std::vector<unsigned char> present(asnCount, 0);
    std::vector<std::uint32_t> providerCounts(asnCount, 0);
    std::vector<std::uint32_t> customerCounts(asnCount, 0);
    std::vector<std::uint32_t> peerCounts(asnCount, 0);
    std::vector<int> presentAsns;
    presentAsns.reserve(std::min<std::size_t>(
        asnCount,
        (parsedData.providerCustomerEdges.size() + parsedData.peerEdges.size()) * 2
    ));

    auto markPresent = [&](int asn) {
        const std::size_t index = static_cast<std::size_t>(asn);
        if (present[index] == 0) {
            present[index] = 1;
            presentAsns.push_back(asn);
        }
    };

    for (const auto& [provider, customer] : parsedData.providerCustomerEdges) {
        markPresent(provider);
        markPresent(customer);
        ++customerCounts[static_cast<std::size_t>(provider)];
        ++providerCounts[static_cast<std::size_t>(customer)];
    }
    for (const auto& [left, right] : parsedData.peerEdges) {
        markPresent(left);
        markPresent(right);
        ++peerCounts[static_cast<std::size_t>(left)];
        ++peerCounts[static_cast<std::size_t>(right)];
    }

    nodes.reserve(std::max(nodes.size(), presentAsns.size()));
    for (const int asn : presentAsns) {
        const std::size_t index = static_cast<std::size_t>(asn);
        if (directAsnIndex[index] != nullptr) {
            continue;
        }
        auto [it, inserted] = nodes.try_emplace(asn, nullptr);
        if (inserted) {
            it->second = std::make_unique<AS>(asn);
        }
        AS* node = it->second.get();
        node->providers.reserve(providerCounts[index]);
        node->customers.reserve(customerCounts[index]);
        node->peers.reserve(peerCounts[index]);
        directAsnIndex[index] = node;
    }

    for (const auto& [provider, customer] : parsedData.providerCustomerEdges) {
        AS* p = directAsnIndex[static_cast<std::size_t>(provider)];
        AS* c = directAsnIndex[static_cast<std::size_t>(customer)];
        p->customers.push_back(c);
        c->providers.push_back(p);
    }

    for (const auto& [left, right] : parsedData.peerEdges) {
        AS* a = directAsnIndex[static_cast<std::size_t>(left)];
        AS* b = directAsnIndex[static_cast<std::size_t>(right)];
        a->peers.push_back(b);
        b->peers.push_back(a);
    }
}

bool Graph::hasCycle() {
    return !buildHierarchyRanks(nodes, nullptr, nullptr, nullptr);
}

bool Graph::buildHierarchy(std::vector<std::vector<AS*>>& ranks) const {
    denseNodeOrderCache_.clear();
    denseTopologyCache_.clear();
    const bool success = buildHierarchyRanks(nodes, &ranks, &denseNodeOrderCache_, &denseTopologyCache_);
    denseTopologyCacheValid_ = success;
    return success;
}

std::vector<std::vector<AS*>> Graph::flattenGraph() const {
    std::vector<std::vector<AS*>> ranks;
    (void)buildHierarchy(ranks);
    return ranks;
}

const std::vector<AS*>& Graph::denseNodeOrder() const {
    return denseNodeOrderCache_;
}

const std::vector<DenseGraphNode>& Graph::denseTopology() const {
    return denseTopologyCache_;
}

void Graph::seedGraph(int asn, const std::string& prefix, bool rovInvalid) {
    AS* node = getOrCreateAS(asn);
    const PrefixId prefixId = getOrCreatePrefixId(prefix);

    Announcement ann;
    ann.as_path = makePathData({asn});
    ann.next_hop_asn = asn;
    ann.recv_relationship = Relationship::ORIGIN;
    ann.rov_invalid = rovInvalid;

    node->policy->storeAnnouncement(prefixId, std::move(ann));
}

void Graph::propagate(const std::vector<std::vector<AS*>>& ranks) {
    std::vector<AS*> allNodes;
    allNodes.reserve(nodes.size());
    for (const auto& [asn, node] : nodes) {
        (void)asn;
        allNodes.push_back(node.get());
    }

    for (const auto& rank : ranks) {
        parallelForNodes(rank, [](AS* node) {
            node->policy->processReceived(node->asn);
        });

        for (AS* node : rank) {
            exportSelectedAnnouncements(
                node,
                node->policy->getPhaseDirtyPrefixes(),
                node->providers,
                Relationship::CUSTOMER,
                exportToProviderOrPeer
            );
            node->policy->clearPhaseDirtyPrefixes();
        }
    }

    for (const auto& [asn, node] : nodes) {
        (void)asn;
        exportSelectedAnnouncements(
            node.get(),
            node->policy->getPeerExportPrefixes(),
            node->peers,
            Relationship::PEER,
            exportToProviderOrPeer
        );
        node->policy->clearPeerExportPrefixes();
    }

    parallelForNodes(allNodes, [](AS* node) {
        node->policy->processReceived(node->asn);
    });

    for (auto rankIt = ranks.rbegin(); rankIt != ranks.rend(); ++rankIt) {
        parallelForNodes(*rankIt, [](AS* node) {
            node->policy->processReceived(node->asn);
        });

        for (AS* node : *rankIt) {
            exportSelectedAnnouncements(
                node,
                node->policy->getCustomerExportPrefixes(),
                node->customers,
                Relationship::PROVIDER,
                alwaysExport
            );
            node->policy->clearCustomerExportPrefixes();
            node->policy->clearPhaseDirtyPrefixes();
        }
    }
}
