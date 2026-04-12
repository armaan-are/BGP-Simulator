#include "BGP.h"

#include <utility>

bool BGP::shouldAccept(const Announcement& announcement) const {
    (void)announcement;
    return true;
}

bool BGP::isBetter(const Announcement& incoming, const Announcement& stored) const {
    if (incoming.recv_relationship != stored.recv_relationship) {
        return incoming.recv_relationship > stored.recv_relationship;
    }
    if (incoming.as_path.size() != stored.as_path.size()) {
        return incoming.as_path.size() < stored.as_path.size();
    }
    return incoming.next_hop_asn < stored.next_hop_asn;
}

void BGP::markRouteAvailableForExport(PrefixId prefix, const Announcement& announcement) {
    phaseDirtyPrefixes.push_back(prefix);
    customerExportPrefixes.push_back(prefix);
    if (announcement.recv_relationship == Relationship::CUSTOMER
        || announcement.recv_relationship == Relationship::ORIGIN) {
        peerExportPrefixes.push_back(prefix);
    }
}

bool BGP::storeAnnouncement(PrefixId prefix, Announcement announcement) {
    auto [it, inserted] = localRib.try_emplace(prefix, std::move(announcement));
    if (inserted) {
        markRouteAvailableForExport(prefix, it->second);
        return true;
    }

    if (isBetter(announcement, it->second)) {
        it->second = std::move(announcement);
        markRouteAvailableForExport(prefix, it->second);
        return true;
    }

    return false;
}

void BGP::enqueueAnnouncement(PrefixId prefix, Announcement announcement) {
    receivedQueue[prefix].push_back(std::move(announcement));
}

const LocalRib& BGP::getLocalRib() const {
    return localRib;
}

LocalRib& BGP::getLocalRib() {
    return localRib;
}

const std::vector<PrefixId>& BGP::getPhaseDirtyPrefixes() const {
    return phaseDirtyPrefixes;
}

const std::vector<PrefixId>& BGP::getPeerExportPrefixes() const {
    return peerExportPrefixes;
}

const std::vector<PrefixId>& BGP::getCustomerExportPrefixes() const {
    return customerExportPrefixes;
}

void BGP::clearPhaseDirtyPrefixes() {
    phaseDirtyPrefixes.clear();
}

void BGP::clearPeerExportPrefixes() {
    peerExportPrefixes.clear();
}

void BGP::clearCustomerExportPrefixes() {
    customerExportPrefixes.clear();
}

void BGP::processReceived(int localAsn) {
    for (auto& [prefix, announcements] : receivedQueue) {
        bool foundCandidate = false;
        Announcement bestCandidate;

        for (Announcement& ann : announcements) {
            if (!shouldAccept(ann)) {
                continue;
            }

            bool pathContainsLocalAsn = false;
            for (int asn : ann.as_path) {
                if (asn == localAsn) {
                    pathContainsLocalAsn = true;
                    break;
                }
            }
            if (pathContainsLocalAsn) {
                continue;
            }

            Announcement candidate = std::move(ann);
            candidate.as_path.push_back(localAsn);

            if (!foundCandidate || isBetter(candidate, bestCandidate)) {
                bestCandidate = std::move(candidate);
                foundCandidate = true;
            }
        }

        if (foundCandidate) {
            storeAnnouncement(prefix, std::move(bestCandidate));
        }
    }
    receivedQueue.clear();
}
