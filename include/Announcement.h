#pragma once

#include <vector>

enum class Relationship {
    PROVIDER = 0,
    PEER = 1,
    CUSTOMER = 2,
    ORIGIN = 3
};

struct Announcement {
    // Stored from origin to current AS so new hops append cheaply.
    std::vector<int> as_path;
    int next_hop_asn;
    Relationship recv_relationship;
    bool rov_invalid = false;
};
