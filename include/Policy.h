#pragma once

#include "Announcement.h"
#include <string>
#include <unordered_map>
#include <vector>

using LocalRib = std::unordered_map<std::string, Announcement>;
using ReceivedQueue = std::unordered_map<std::string, std::vector<Announcement>>;

class Policy {
    public:
        virtual ~Policy() = default;
        virtual void processReceived(int localAsn) = 0;
        virtual void storeAnnouncement(const Announcement& announcement) = 0;
        virtual void enqueueAnnouncement(const Announcement& announcement) = 0;
        virtual const LocalRib& getLocalRib() const = 0;
        virtual LocalRib& getLocalRib() = 0;
};
