#pragma once

#include <vector>
#include <memory>
#include "BGP.h"

class AS {
public:
    int asn;

    std::vector<std::weak_ptr<AS>> providers;
    std::vector<std::weak_ptr<AS>> customers;
    std::vector<std::weak_ptr<AS>> peers;

    explicit AS(int asn);
    void enableROV();
    int rank = -1; // Im storing -1 as the default value bc -1 will be the value for unassigned rank

    std::unique_ptr<Policy> policy;
};
