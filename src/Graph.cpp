#include "Graph.h"
#include <algorithm>
#include <queue>
#include <thread>
#include <vector>

namespace {
constexpr std::size_t PARALLEL_MIN_WORK_ITEMS = 512;
constexpr unsigned int MAX_WORKERS = 2;

template <typename NodePtrCollection, typename Func>
void parallelForNodes(const NodePtrCollection& nodes, Func&& func) {
    const std::size_t count = nodes.size();
    if (count < PARALLEL_MIN_WORK_ITEMS) {
        for (AS* node : nodes) {
            func(node);
        }
        return;
    }

    const unsigned int workerCount = std::min<unsigned int>(MAX_WORKERS, std::thread::hardware_concurrency() == 0
        ? 1
        : std::thread::hardware_concurrency());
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

void Graph::reservePolicyStorage() {
    const std::size_t prefixes = prefixCount();
    for (const auto& [asn, node] : nodes) {
        (void)asn;
        node->policy->reserveForPrefixes(prefixes);
    }
}

void Graph::finalizeTopology() {
    for (const auto& [asn, node] : nodes) {
        (void)asn;
        std::sort(node->providers.begin(), node->providers.end(), [](const AS* left, const AS* right) {
            return left->asn < right->asn;
        });
        node->providers.erase(std::unique(node->providers.begin(), node->providers.end()), node->providers.end());

        std::sort(node->customers.begin(), node->customers.end(), [](const AS* left, const AS* right) {
            return left->asn < right->asn;
        });
        node->customers.erase(std::unique(node->customers.begin(), node->customers.end()), node->customers.end());

        std::sort(node->peers.begin(), node->peers.end(), [](const AS* left, const AS* right) {
            return left->asn < right->asn;
        });
        node->peers.erase(std::unique(node->peers.begin(), node->peers.end()), node->peers.end());
    }
}

bool Graph::hasCycle() {
    std::unordered_map<const AS*, std::size_t> indegree;
    indegree.reserve(nodes.size());

    std::queue<AS*> ready;

    for (const auto& [asn, node] : nodes) {
        indegree.emplace(node.get(), node->providers.size());
        if (node->providers.empty()) {
            ready.push(node.get());
        }
    }

    std::size_t visitedCount = 0;

    while (!ready.empty()) {
        AS* node = ready.front();
        ready.pop();
        ++visitedCount;

        for (AS* customer : node->customers) {
            auto indegreeIt = indegree.find(customer);
            if (indegreeIt == indegree.end() || indegreeIt->second == 0) {
                continue;
            }

            --indegreeIt->second;
            if (indegreeIt->second == 0) {
                ready.push(customer);
            }
        }
    }

    return visitedCount != nodes.size();
}

std::vector<std::vector<AS*>> Graph::flattenGraph() const {
    std::queue<AS*> q;
    for (const auto& [asn, node] : nodes) {
        node->rank = -1;
        if (node->customers.empty()) {
            node->rank = 0;
            q.push(node.get());
        }
    }

    int maxRank = 0;

    while (!q.empty()) {
        AS* node = q.front();
        q.pop();

        for (AS* provider : node->providers) {
            if (node->rank + 1 > provider->rank) {
                provider->rank = node->rank + 1;
                maxRank = std::max(maxRank, provider->rank);
                q.push(provider);
            }
        }
    }

    std::vector<std::vector<AS*>> ranks(maxRank + 1);
    for (const auto& [asn, node] : nodes) {
        if (node->rank < 0) {
            node->rank = 0;
        }
        ranks[node->rank].push_back(node.get());
    }

    return ranks;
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
