#pragma once

#include <vector>
#include <memory>

class AS {
public:
    int asn;

    std::vector<std::shared_ptr<AS>> providers;
    std::vector<std::shared_ptr<AS>> customers;
    std::vector<std::shared_ptr<AS>> peers;

    AS(int asn);
};