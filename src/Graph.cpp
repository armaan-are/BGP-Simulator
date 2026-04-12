#include "Graph.h"
#include <vector>
#include "Policy.h"
#include "BGP.h"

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

#include <queue>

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
    // assign rank 0 to all ASes with no customers
    std::queue<std::shared_ptr<AS>> q;
    for (auto& [asn, node] : nodes) {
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
        ranks[node->rank].push_back(node);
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

    node->policy->localRib[prefix] = ann;
}

// helper to build a modified announcement when sending
static Announcement makeForwarded(const Announcement& ann, int senderAsn, Relationship rel) {
    Announcement forwarded = ann;
    forwarded.as_path.push_front(senderAsn);
    forwarded.next_hop_asn = senderAsn;
    forwarded.recv_relationship = rel;
    return forwarded;
}
    
void Graph::propagate(std::vector<std::vector<std::shared_ptr<AS>>>& ranks) {
    // --- PHASE 1: UP ---
    // go from rank 0 upward
    for (auto& rank : ranks) {
        for (auto& node : rank) {
            // send all local RIB announcements to providers
            for (auto& weakProvider : node->providers) {
                auto provider = weakProvider.lock();
                if (!provider) continue;
                for (auto& [prefix, ann] : node->policy->localRib) {
                    auto forwarded = makeForwarded(ann, node->asn, Relationship::CUSTOMER);
                    provider->policy->receivedQueue[prefix].push_back(forwarded);
                }
            }
        }
        // process received queue for next rank up
        // (handled at start of next iteration when we process that rank)
        for (auto& node : rank) {
            node->policy->processReceived();
        }
    }

    // --- PHASE 2: ACROSS (peers) ---
    // first ALL nodes send to peers
    for (auto& [asn, node] : nodes) {
        for (auto& weakPeer : node->peers) {
            auto peer = weakPeer.lock();
            if (!peer) continue;
            for (auto& [prefix, ann] : node->policy->localRib) {
                auto forwarded = makeForwarded(ann, node->asn, Relationship::PEER);
                peer->policy->receivedQueue[prefix].push_back(forwarded);
            }
        }
    }
    // then ALL nodes process
    for (auto& [asn, node] : nodes) {
        node->policy->processReceived();
    }

    // --- PHASE 3: DOWN ---
    // go from highest rank downward
    for (int i = ranks.size() - 1; i >= 0; --i) {
        for (auto& node : ranks[i]) {
            for (auto& weakCustomer : node->customers) {
                auto customer = weakCustomer.lock();
                if (!customer) continue;
                for (auto& [prefix, ann] : node->policy->localRib) {
                    auto forwarded = makeForwarded(ann, node->asn, Relationship::PROVIDER);
                    customer->policy->receivedQueue[prefix].push_back(forwarded);
                }
            }
        }
        // process the rank below
        if (i > 0) {
            for (auto& node : ranks[i - 1]) {
                node->policy->processReceived();
            }
        }
    }
}