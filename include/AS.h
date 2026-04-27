#pragma once

#include <vector>
#include <memory>
#include "BGP.h"

class AS {
public:
    int asn;
    int denseIndex = -1;

    std::vector<AS*> providers;
    std::vector<AS*> customers;
    std::vector<AS*> peers;
    bool rovEnabled = false;

    explicit AS(int asn);
    void enableROV();
    int rank = -1; // Im storing -1 as the default value bc -1 will be the value for unassigned rank

    std::unique_ptr<Policy> policy;
};
