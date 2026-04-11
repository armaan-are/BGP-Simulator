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
    bool hasCycle();
};
