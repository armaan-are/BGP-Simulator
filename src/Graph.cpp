#include "Graph.h"
#include <algorithm>
#include <queue>
#include <vector>

std::shared_ptr<AS> Graph::getOrCreateAS(int asn) {
    auto [it, inserted] = nodes.try_emplace(asn, nullptr);
    if (inserted) {
        it->second = std::make_shared<AS>(asn);
    }
    return it->second;
}

void Graph::addProviderCustomer(int provider, int customer) {
    auto p = getOrCreateAS(provider);
    auto c = getOrCreateAS(customer);

    p->customers.push_back(c);
    c->providers.push_back(p);
}

void Graph::addPeer(int as1, int as2) {
    auto a = getOrCreateAS(as1);
    auto b = getOrCreateAS(as2);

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

void exportAnnouncements(
    const std::shared_ptr<AS>& source,
    const std::vector<std::weak_ptr<AS>>& neighbors,
    Relationship relationshipSeenByNeighbor,
    bool (*shouldExport)(const Announcement&)
) {
    const LocalRib& localRib = source->policy->getLocalRib();
    for (const auto& weakNeighbor : neighbors) {
        auto neighbor = weakNeighbor.lock();
        if (!neighbor) {
            continue;
        }

        for (const auto& [prefix, announcement] : localRib) {
            if (!shouldExport(announcement)) {
                continue;
            }

            Announcement forwarded = announcement;
            forwarded.next_hop_asn = source->asn;
            forwarded.recv_relationship = relationshipSeenByNeighbor;
            neighbor->policy->enqueueAnnouncement(forwarded);
        }
    }
}

bool alwaysExport(const Announcement&) {
    return true;
}
}

bool Graph::hasCycle() {
    std::unordered_map<int, std::size_t> indegree;
    indegree.reserve(nodes.size());

    std::queue<std::shared_ptr<AS>> ready;

    for (const auto& [asn, node] : nodes) {
        indegree.emplace(asn, node->providers.size());
        if (node->providers.empty()) {
            ready.push(node);
        }
    }

    std::size_t visitedCount = 0;

    while (!ready.empty()) {
        auto node = ready.front();
        ready.pop();
        ++visitedCount;

        for (const auto& weakCustomer : node->customers) {
            auto customer = weakCustomer.lock();
            if (!customer) {
                continue;
            }

            auto indegreeIt = indegree.find(customer->asn);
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

std::vector<std::vector<std::shared_ptr<AS>>> Graph::flattenGraph() const {
    std::queue<std::shared_ptr<AS>> q;
    for (const auto& [asn, node] : nodes) {
        node->rank = -1;
        if (node->customers.empty()) {
            node->rank = 0;
            q.push(node);
        }
    }

    int maxRank = 0;

    while (!q.empty()) {
        auto node = q.front();
        q.pop();

        for (const auto& weakProvider : node->providers) {
            auto provider = weakProvider.lock();
            if (!provider) {
                continue;
            }

            if (node->rank + 1 > provider->rank) {
                provider->rank = node->rank + 1;
                maxRank = std::max(maxRank, provider->rank);
                q.push(provider);
            }
        }
    }

    std::vector<std::vector<std::shared_ptr<AS>>> ranks(maxRank + 1);
    for (const auto& [asn, node] : nodes) {
        if (node->rank < 0) {
            node->rank = 0;
        }
        ranks[node->rank].push_back(node);
    }

    return ranks;
}

void Graph::seedGraph(int asn, const std::string& prefix, bool rovInvalid) {
    auto node = getOrCreateAS(asn);

    Announcement ann;
    ann.prefix = prefix;
    ann.as_path = {asn};
    ann.next_hop_asn = asn;
    ann.recv_relationship = Relationship::ORIGIN;
    ann.rov_invalid = rovInvalid;

    node->policy->storeAnnouncement(ann);
}

void Graph::propagate(const std::vector<std::vector<std::shared_ptr<AS>>>& ranks) {
    for (const auto& rank : ranks) {
        for (const auto& node : rank) {
            node->policy->processReceived(node->asn);
        }

        for (const auto& node : rank) {
            exportAnnouncements(node, node->providers, Relationship::CUSTOMER, exportToProviderOrPeer);
        }
    }

    for (const auto& [asn, node] : nodes) {
        (void)asn;
        exportAnnouncements(node, node->peers, Relationship::PEER, exportToProviderOrPeer);
    }

    for (const auto& [asn, node] : nodes) {
        (void)asn;
        node->policy->processReceived(node->asn);
    }

    for (auto rankIt = ranks.rbegin(); rankIt != ranks.rend(); ++rankIt) {
        for (const auto& node : *rankIt) {
            node->policy->processReceived(node->asn);
        }

        for (const auto& node : *rankIt) {
            exportAnnouncements(node, node->customers, Relationship::PROVIDER, alwaysExport);
        }
    }
}
