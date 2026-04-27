#pragma once

#include <string>
#include <vector>
#include "Graph.h"

struct ParsedGraphData {
    std::vector<std::pair<int, int>> providerCustomerEdges;
    std::vector<std::pair<int, int>> peerEdges;
    int maxAsn = -1;
};

class Parser {
public:
    static ParsedGraphData parseFile(const std::string& filename);
};
