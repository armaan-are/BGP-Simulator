#include "Graph.h"

std::shared_ptr<AS> Graph::getOrCreateAS(int asn) {
    if (nodes.find(asn) == nodes.end()) {
        nodes[asn] = std::make_shared<AS>(asn);
    }
    return nodes[asn];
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

#include <unordered_set>

bool dfsCycle(std::shared_ptr<AS> node,
              std::unordered_set<int>& visiting,
              std::unordered_set<int>& visited) {

    if (visiting.count(node->asn)) return true;
    if (visited.count(node->asn)) return false;

    visiting.insert(node->asn);

    for (auto& provider : node->providers) {
        if (dfsCycle(provider, visiting, visited)) return true;
    }

    visiting.erase(node->asn);
    visited.insert(node->asn);

    return false;
}

bool Graph::hasCycle() {
    std::unordered_set<int> visiting;
    std::unordered_set<int> visited;

    for (auto& pair : nodes) {
        if (dfsCycle(pair.second, visiting, visited)) {
            return true;
        }
    }
    return false;
}