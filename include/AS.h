#pragma once

#include <vector>
#include <memory>

class AS {
public:
    int asn;

    std::vector<std::weak_ptr<AS>> providers;
    std::vector<std::weak_ptr<AS>> customers;
    std::vector<std::weak_ptr<AS>> peers;

    explicit AS(int asn);
};
