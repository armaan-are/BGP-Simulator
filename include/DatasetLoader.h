#pragma once

#include <string>
#include <vector>
#include <unordered_set>
#include "Graph.h"

struct SeedAnnouncement {
    int seedAsn;
    std::string prefix;
    bool rovInvalid;
};

struct DatasetPaths {
    std::string graphFile;
    std::string announcementsFile;
    std::string rovFile;
};

class DatasetLoader {
public:
    static DatasetPaths resolveInputs(const std::vector<std::string>& args);
    static std::vector<SeedAnnouncement> loadAnnouncements(const std::string& filename);
    static std::unordered_set<int> loadROVASNs(const std::string& filename);
    static void applyROVPolicies(Graph& graph, const std::unordered_set<int>& rovAsns);
};
