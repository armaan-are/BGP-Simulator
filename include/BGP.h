#pragma once

#include "Policy.h"
#include <unordered_map>
#include <vector>
#include <string>

class BGP : public Policy {
public:
    void processReceived(int localAsn) override;
    bool storeAnnouncement(PrefixId prefix, Announcement announcement) override;
    void enqueueAnnouncement(PrefixId prefix, Announcement announcement) override;
    const LocalRib& getLocalRib() const override;
    LocalRib& getLocalRib() override;
    const std::vector<PrefixId>& getPhaseDirtyPrefixes() const override;
    const std::vector<PrefixId>& getPeerExportPrefixes() const override;
    const std::vector<PrefixId>& getCustomerExportPrefixes() const override;
    void clearPhaseDirtyPrefixes() override;
    void clearPeerExportPrefixes() override;
    void clearCustomerExportPrefixes() override;

protected:
    LocalRib localRib;
    ReceivedQueue receivedQueue;
    std::vector<PrefixId> phaseDirtyPrefixes;
    std::vector<PrefixId> peerExportPrefixes;
    std::vector<PrefixId> customerExportPrefixes;

    virtual bool shouldAccept(const Announcement& announcement) const;
    bool isBetter(const Announcement& incoming, const Announcement& stored) const;
    void markRouteAvailableForExport(PrefixId prefix, const Announcement& announcement);
};
