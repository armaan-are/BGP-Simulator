#pragma once

#include "Announcement.h"
#include <cstddef>
#include <optional>
#include <vector>

using PrefixId = int;

class Policy {
    public:
        virtual ~Policy() = default;
        virtual void processReceived(int localAsn) = 0;
        virtual bool storeAnnouncement(PrefixId prefix, Announcement announcement) = 0;
        virtual void enqueueAnnouncement(PrefixId prefix, Announcement announcement) = 0;
        virtual bool hasRoute(PrefixId prefix) const = 0;
        virtual const Announcement* getRoute(PrefixId prefix) const = 0;
        virtual const std::vector<PrefixId>& getActiveLocalPrefixes() const = 0;
        virtual const std::vector<PrefixId>& getPhaseDirtyPrefixes() const = 0;
        virtual const std::vector<PrefixId>& getPeerExportPrefixes() const = 0;
        virtual const std::vector<PrefixId>& getCustomerExportPrefixes() const = 0;
        virtual void clearPhaseDirtyPrefixes() = 0;
        virtual void clearPeerExportPrefixes() = 0;
        virtual void clearCustomerExportPrefixes() = 0;
        virtual void reserveForPrefixes(std::size_t prefixCount) = 0;
};
