#pragma once

#include "Policy.h"
#include <unordered_map>
#include <vector>
#include <string>

class BGP : public Policy {
public:
    LocalRib localRib;
    ReceivedQueue receivedQueue;

    void processReceived(int localAsn) override;
    void storeAnnouncement(const Announcement& announcement) override;
    void enqueueAnnouncement(const Announcement& announcement) override;
    const LocalRib& getLocalRib() const override;
    LocalRib& getLocalRib() override;

    bool isBetter(const Announcement& incoming, const Announcement& stored) const;
};
