#include "Graph.h"
#include <algorithm>
#include <queue>
#include <vector>

AS* Graph::getOrCreateAS(int asn) {
    auto [it, inserted] = nodes.try_emplace(asn, nullptr);
    if (inserted) {
        it->second = std::make_unique<AS>(asn);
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
    const LocalRib& localRib = source->policy->getLocalRib();
    if (prefixes.empty() || neighbors.empty()) {
        return;
    }

    for (AS* neighbor : neighbors) {
        for (const PrefixId prefix : prefixes) {
            auto localRibIt = localRib.find(prefix);
            if (localRibIt == localRib.end()) {
                continue;
            }

            const Announcement& announcement = localRibIt->second;
            if (!shouldExport(announcement)) {
                continue;
            }

            Announcement forwarded = announcement;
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

bool Graph::hasCycle() {
    std::unordered_map<int, std::size_t> indegree;
    indegree.reserve(nodes.size());

    std::queue<AS*> ready;

    for (const auto& [asn, node] : nodes) {
        indegree.emplace(asn, node->providers.size());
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
    ann.as_path = {asn};
    ann.next_hop_asn = asn;
    ann.recv_relationship = Relationship::ORIGIN;
    ann.rov_invalid = rovInvalid;

    node->policy->storeAnnouncement(prefixId, std::move(ann));
}

void Graph::propagate(const std::vector<std::vector<AS*>>& ranks) {
    for (const auto& rank : ranks) {
        for (AS* node : rank) {
            node->policy->processReceived(node->asn);
        }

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

    for (const auto& [asn, node] : nodes) {
        (void)asn;
        node->policy->processReceived(node->asn);
    }

    for (auto rankIt = ranks.rbegin(); rankIt != ranks.rend(); ++rankIt) {
        for (AS* node : *rankIt) {
            node->policy->processReceived(node->asn);
        }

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
