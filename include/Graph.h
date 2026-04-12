#pragma once

#include <unordered_map>
#include <memory>
#include "AS.h"

class Graph {
public:
    std::unordered_map<int, std::shared_ptr<AS>> nodes;

    std::shared_ptr<AS> getOrCreateAS(int asn);

    void addProviderCustomer(int provider, int customer);
    void addPeer(int as1, int as2);
    void enableROV(int asn);
    bool hasCycle();
    std::vector<std::vector<std::shared_ptr<AS>>> flattenGraph() const;
    void seedGraph(int asn, const std::string& prefix, bool rovInvalid = false);
    void propagate(const std::vector<std::vector<std::shared_ptr<AS>>>& ranks);
};
