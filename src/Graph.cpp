#include "Graph.h"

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
