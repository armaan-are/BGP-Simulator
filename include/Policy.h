#pragma once

#include "Announcement.h"
#include <unordered_map>
#include <vector>

using PrefixId = int;
using LocalRib = std::unordered_map<PrefixId, Announcement>;
using ReceivedQueue = std::unordered_map<PrefixId, std::vector<Announcement>>;

class Policy {
    public:
        virtual ~Policy() = default;
        virtual void processReceived(int localAsn) = 0;
        virtual bool storeAnnouncement(PrefixId prefix, Announcement announcement) = 0;
        virtual void enqueueAnnouncement(PrefixId prefix, Announcement announcement) = 0;
        virtual const LocalRib& getLocalRib() const = 0;
        virtual LocalRib& getLocalRib() = 0;
        virtual const std::vector<PrefixId>& getPhaseDirtyPrefixes() const = 0;
        virtual const std::vector<PrefixId>& getPeerExportPrefixes() const = 0;
        virtual const std::vector<PrefixId>& getCustomerExportPrefixes() const = 0;
        virtual void clearPhaseDirtyPrefixes() = 0;
        virtual void clearPeerExportPrefixes() = 0;
        virtual void clearCustomerExportPrefixes() = 0;
};
