#include "BGP.h"

bool BGP::isBetter(const Announcement& incoming, const Announcement& stored) const {
    if (incoming.recv_relationship != stored.recv_relationship)
        return incoming.recv_relationship > stored.recv_relationship;
    if (incoming.as_path.size() != stored.as_path.size())
        return incoming.as_path.size() < stored.as_path.size();
    return incoming.next_hop_asn < stored.next_hop_asn;
}

void BGP::storeAnnouncement(const Announcement& announcement) {
    auto it = localRib.find(announcement.prefix);
    if (it == localRib.end() || isBetter(announcement, it->second)) {
        localRib[announcement.prefix] = announcement;
    }
}

void BGP::enqueueAnnouncement(const Announcement& announcement) {
    receivedQueue[announcement.prefix].push_back(announcement);
}

const LocalRib& BGP::getLocalRib() const {
    return localRib;
}

LocalRib& BGP::getLocalRib() {
    return localRib;
}

void BGP::processReceived(int localAsn) {
    for (auto& [prefix, announcements] : receivedQueue) {
        for (auto& ann : announcements) {
            Announcement stored = ann;
            stored.prefix = prefix;
            stored.as_path.push_front(localAsn);
            storeAnnouncement(stored);
        }
    }
    receivedQueue.clear();
}
