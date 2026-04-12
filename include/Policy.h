#pragma once

#include "Announcement.h"

class Policy {
    public:
        virtual ~Policy() = default;
        virtual void processReceived() = 0;
};