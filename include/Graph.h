#pragma once

#include <unordered_map>
#include <optional>
#include <memory>
#include <string>
#include <vector>
#include "AS.h"

struct ParsedGraphData;

class Graph {
public:
    Graph();

    std::unordered_map<int, std::unique_ptr<AS>> nodes;

    AS* getOrCreateAS(int asn);

    void addProviderCustomer(int provider, int customer);
    void addPeer(int as1, int as2);
    void enableROV(int asn);
    bool buildHierarchy(std::vector<std::vector<AS*>>& ranks) const;
    bool hasCycle();
    std::vector<std::vector<AS*>> flattenGraph() const;
    void seedGraph(int asn, const std::string& prefix, bool rovInvalid = false);
    void propagate(const std::vector<std::vector<AS*>>& ranks);
    void finalizeTopology();
    void buildFromParsedData(const ParsedGraphData& parsedData);
    PrefixId getOrCreatePrefixId(const std::string& prefix);
    std::optional<PrefixId> findPrefixId(const std::string& prefix) const;
    const std::string& getPrefix(PrefixId prefixId) const;
    std::size_t prefixCount() const;
    void reservePolicyStorage();
    std::size_t providerCustomerEdgeCount() const;
    std::size_t peerEdgeCount() const;

private:
    std::vector<AS*> directAsnIndex;
    std::unordered_map<std::string, PrefixId> prefixToId;
    std::vector<std::string> idToPrefix;
    std::size_t providerCustomerEdgeCount_ = 0;
    std::size_t peerEdgeCount_ = 0;
};
