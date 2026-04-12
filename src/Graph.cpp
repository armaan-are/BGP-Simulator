#include "Graph.h"
#include <vector>
#include <queue>
#include <algorithm>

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

std::vector<std::vector<std::shared_ptr<AS>>> Graph::flattenGraph() {
    for (auto& [asn, node] : nodes) {
        (void)asn;
        node->rank = -1;
    }

    // assign rank 0 to all ASes with no customers
    std::queue<std::shared_ptr<AS>> q;
    for (auto& [asn, node] : nodes) {
        (void)asn;
        if (node->customers.empty()) {
            node->rank = 0;
            q.push(node);
        }
    }

    int maxRank = 0;

    // BFS upward through providers
    while (!q.empty()) {
        auto node = q.front();
        q.pop();

        for (auto& weakProvider : node->providers) {
            auto provider = weakProvider.lock();
            if (!provider) continue;

            // only update if our rank + 1 is higher
            if (node->rank + 1 > provider->rank) {
                provider->rank = node->rank + 1;
                maxRank = std::max(maxRank, provider->rank);
                q.push(provider);
            }
        }
    }

    // bucket ASes into their ranks
    std::vector<std::vector<std::shared_ptr<AS>>> ranks(maxRank + 1);
    for (auto& [asn, node] : nodes) {
        (void)asn;
        if (node->rank >= 0) {
            ranks[node->rank].push_back(node);
        }
    }

    return ranks;
}

void Graph::seedGraph(int asn, const std::string& prefix) {
    auto node = getOrCreateAS(asn);
    
    Announcement ann;
    ann.prefix = prefix;
    ann.as_path = {asn};
    ann.next_hop_asn = asn;
    ann.recv_relationship = Relationship::ORIGIN;
    ann.rov_invalid = false;

    node->policy->storeAnnouncement(ann);
}

static Announcement makeForwarded(const Announcement& ann, int senderAsn, Relationship rel) {
    Announcement forwarded = ann;
    forwarded.next_hop_asn = senderAsn;
    forwarded.recv_relationship = rel;
    return forwarded;
}

static void sendToProviders(const std::shared_ptr<AS>& node) {
    for (const auto& weakProvider : node->providers) {
        auto provider = weakProvider.lock();
        if (!provider) {
            continue;
        }

        for (const auto& [prefix, ann] : node->policy->getLocalRib()) {
            (void)prefix;
            provider->policy->enqueueAnnouncement(
                makeForwarded(ann, node->asn, Relationship::CUSTOMER)
            );
        }
    }
}

static void sendToPeers(const std::shared_ptr<AS>& node) {
    for (const auto& weakPeer : node->peers) {
        auto peer = weakPeer.lock();
        if (!peer) {
            continue;
        }

        for (const auto& [prefix, ann] : node->policy->getLocalRib()) {
            (void)prefix;
            peer->policy->enqueueAnnouncement(
                makeForwarded(ann, node->asn, Relationship::PEER)
            );
        }
    }
}

static void sendToCustomers(const std::shared_ptr<AS>& node) {
    for (const auto& weakCustomer : node->customers) {
        auto customer = weakCustomer.lock();
        if (!customer) {
            continue;
        }

        for (const auto& [prefix, ann] : node->policy->getLocalRib()) {
            (void)prefix;
            customer->policy->enqueueAnnouncement(
                makeForwarded(ann, node->asn, Relationship::PROVIDER)
            );
        }
    }
}

void Graph::propagate(const std::vector<std::vector<std::shared_ptr<AS>>>& ranks) {
    // --- PHASE 1: UP ---
    for (std::size_t rankIndex = 0; rankIndex < ranks.size(); ++rankIndex) {
        for (const auto& node : ranks[rankIndex]) {
            sendToProviders(node);
        }

        if (rankIndex + 1 < ranks.size()) {
            for (const auto& node : ranks[rankIndex + 1]) {
                node->policy->processReceived(node->asn);
            }
        }
    }

    // --- PHASE 2: ACROSS (peers) ---
    for (auto& [asn, node] : nodes) {
        (void)asn;
        sendToPeers(node);
    }

    for (auto& [asn, node] : nodes) {
        (void)asn;
        node->policy->processReceived(node->asn);
    }

    // --- PHASE 3: DOWN ---
    for (std::size_t offset = 0; offset < ranks.size(); ++offset) {
        const std::size_t rankIndex = ranks.size() - 1 - offset;
        for (const auto& node : ranks[rankIndex]) {
            sendToCustomers(node);
        }

        if (rankIndex > 0) {
            for (const auto& node : ranks[rankIndex - 1]) {
                node->policy->processReceived(node->asn);
            }
        }
    }
}
