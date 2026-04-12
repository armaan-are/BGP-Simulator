#pragma once

#include "Policy.h"
#include <cstdint>
#include <optional>
#include <vector>
#include <string>

class BGP : public Policy {
public:
    void processReceived(int localAsn) override;
    bool storeAnnouncement(PrefixId prefix, Announcement announcement) override;
    void enqueueAnnouncement(PrefixId prefix, Announcement announcement) override;
    bool hasRoute(PrefixId prefix) const override;
    const Announcement* getRoute(PrefixId prefix) const override;
    const std::vector<PrefixId>& getActiveLocalPrefixes() const override;
    const std::vector<PrefixId>& getPhaseDirtyPrefixes() const override;
    const std::vector<PrefixId>& getPeerExportPrefixes() const override;
    const std::vector<PrefixId>& getCustomerExportPrefixes() const override;
    void clearPhaseDirtyPrefixes() override;
    void clearPeerExportPrefixes() override;
    void clearCustomerExportPrefixes() override;
    void reserveForPrefixes(std::size_t prefixCount) override;

protected:
    std::vector<std::optional<Announcement>> localRib;
    std::vector<std::vector<Announcement>> receivedQueue;
    std::vector<PrefixId> activeLocalPrefixes;
    std::vector<PrefixId> activeReceivedPrefixes;
    std::vector<unsigned char> localRibPresent;
    std::vector<unsigned char> receivedQueueActive;
    std::vector<PrefixId> phaseDirtyPrefixes;
    std::vector<PrefixId> peerExportPrefixes;
    std::vector<PrefixId> customerExportPrefixes;
    std::vector<std::uint32_t> phaseDirtyMarks;
    std::vector<std::uint32_t> peerExportMarks;
    std::vector<std::uint32_t> customerExportMarks;
    std::uint32_t phaseDirtyEpoch = 1;
    std::uint32_t peerExportEpoch = 1;
    std::uint32_t customerExportEpoch = 1;

    virtual bool shouldAccept(const Announcement& announcement) const;
    bool isBetter(const Announcement& incoming, const Announcement& stored) const;
    void markRouteAvailableForExport(PrefixId prefix, const Announcement& announcement);
    void ensurePrefixCapacity(PrefixId prefix);
};
