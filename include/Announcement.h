#pragma once

#include <string>
#include <deque>

enum class Relationship {
    PROVIDER = 0,
    PEER = 1,
    CUSTOMER = 2,
    ORIGIN = 3
};

struct Announcement {
    std::string prefix;
    std::deque<int> as_path;
    int next_hop_asn;
    Relationship recv_relationship;
    bool rov_invalid = false;
};