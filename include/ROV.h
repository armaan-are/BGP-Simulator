#pragma once

#include "BGP.h"

class ROV : public BGP {
public:
    bool shouldAccept(const Announcement& announcement) const override;
};
