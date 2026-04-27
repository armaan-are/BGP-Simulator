#include "BGP.h"

#include <algorithm>
#include <utility>

namespace {
void advanceEpoch(std::vector<std::uint32_t>& marks, std::uint32_t& epoch) {
    ++epoch;
    if (epoch == 0) {
        std::fill(marks.begin(), marks.end(), 0);
        epoch = 1;
    }
}
}

void BGP::ensurePrefixCapacity(PrefixId prefix) {
    const std::size_t requiredSize = static_cast<std::size_t>(prefix) + 1;
    if (requiredSize <= localRib.size()) {
        return;
    }

    localRib.resize(requiredSize);
    receivedQueue.resize(requiredSize);
    localRibPresent.resize(requiredSize, 0);
    receivedQueueActive.resize(requiredSize, 0);
    phaseDirtyMarks.resize(requiredSize, 0);
    peerExportMarks.resize(requiredSize, 0);
    customerExportMarks.resize(requiredSize, 0);
}

bool BGP::shouldAccept(const Announcement& announcement) const {
    (void)announcement;
    return true;
}

bool BGP::isBetter(const Announcement& incoming, const Announcement& stored) const {
    if (incoming.recv_relationship != stored.recv_relationship) {
        return incoming.recv_relationship > stored.recv_relationship;
    }
    if (incoming.as_path->path.size() != stored.as_path->path.size()) {
        return incoming.as_path->path.size() < stored.as_path->path.size();
    }
    return incoming.next_hop_asn < stored.next_hop_asn;
}

void BGP::markRouteAvailableForExport(PrefixId prefix, const Announcement& announcement) {
    const std::size_t index = static_cast<std::size_t>(prefix);

    if (phaseDirtyMarks[index] != phaseDirtyEpoch) {
        phaseDirtyMarks[index] = phaseDirtyEpoch;
        phaseDirtyPrefixes.push_back(prefix);
    }
    if (customerExportMarks[index] != customerExportEpoch) {
        customerExportMarks[index] = customerExportEpoch;
        customerExportPrefixes.push_back(prefix);
    }
    if (announcement.recv_relationship == Relationship::CUSTOMER
        || announcement.recv_relationship == Relationship::ORIGIN) {
        if (peerExportMarks[index] != peerExportEpoch) {
            peerExportMarks[index] = peerExportEpoch;
            peerExportPrefixes.push_back(prefix);
        }
    }
}

bool BGP::storeAnnouncement(PrefixId prefix, Announcement announcement) {
    ensurePrefixCapacity(prefix);
    const std::size_t index = static_cast<std::size_t>(prefix);
    std::optional<Announcement>& slot = localRib[index];

    if (!slot.has_value()) {
        slot = std::move(announcement);
        localRibPresent[index] = 1;
        activeLocalPrefixes.push_back(prefix);
        markRouteAvailableForExport(prefix, *slot);
        return true;
    }

    if (isBetter(announcement, *slot)) {
        slot = std::move(announcement);
        markRouteAvailableForExport(prefix, *slot);
        return true;
    }

    return false;
}

void BGP::enqueueAnnouncement(PrefixId prefix, Announcement announcement) {
    ensurePrefixCapacity(prefix);
    const std::size_t index = static_cast<std::size_t>(prefix);
    if (receivedQueueActive[index] == 0) {
        receivedQueueActive[index] = 1;
        activeReceivedPrefixes.push_back(prefix);
    }
    receivedQueue[index].push_back(std::move(announcement));
}

bool BGP::hasRoute(PrefixId prefix) const {
    const std::size_t index = static_cast<std::size_t>(prefix);
    return index < localRibPresent.size() && localRibPresent[index] != 0;
}

const Announcement* BGP::getRoute(PrefixId prefix) const {
    if (!hasRoute(prefix)) {
        return nullptr;
    }
    return &(*localRib[static_cast<std::size_t>(prefix)]);
}

const std::vector<PrefixId>& BGP::getActiveLocalPrefixes() const {
    return activeLocalPrefixes;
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
    advanceEpoch(phaseDirtyMarks, phaseDirtyEpoch);
}

void BGP::clearPeerExportPrefixes() {
    peerExportPrefixes.clear();
    advanceEpoch(peerExportMarks, peerExportEpoch);
}

void BGP::clearCustomerExportPrefixes() {
    customerExportPrefixes.clear();
    advanceEpoch(customerExportMarks, customerExportEpoch);
}

void BGP::reserveForPrefixes(std::size_t prefixCount) {
    localRib.reserve(prefixCount);
    receivedQueue.reserve(prefixCount);
    localRibPresent.reserve(prefixCount);
    receivedQueueActive.reserve(prefixCount);
    activeLocalPrefixes.reserve(prefixCount);
    activeReceivedPrefixes.reserve(prefixCount);
    phaseDirtyPrefixes.reserve(prefixCount);
    peerExportPrefixes.reserve(prefixCount);
    customerExportPrefixes.reserve(prefixCount);
    phaseDirtyMarks.reserve(prefixCount);
    peerExportMarks.reserve(prefixCount);
    customerExportMarks.reserve(prefixCount);
}

void BGP::processReceived(int localAsn) {
    for (const PrefixId prefix : activeReceivedPrefixes) {
        std::vector<Announcement>& announcements = receivedQueue[static_cast<std::size_t>(prefix)];
        const Announcement* bestCandidate = nullptr;

        for (const Announcement& ann : announcements) {
            if (!shouldAccept(ann)) {
                continue;
            }

            bool pathContainsLocalAsn = false;
            for (int asn : ann.as_path->path) {
                if (asn == localAsn) {
                    pathContainsLocalAsn = true;
                    break;
                }
            }
            if (pathContainsLocalAsn) {
                continue;
            }

            if (bestCandidate == nullptr || isBetter(ann, *bestCandidate)) {
                bestCandidate = &ann;
            }
        }

        if (bestCandidate != nullptr) {
            Announcement selected = *bestCandidate;
            std::vector<int> extendedPath = bestCandidate->as_path->path;
            extendedPath.push_back(localAsn);
            selected.as_path = makePathData(std::move(extendedPath));
            storeAnnouncement(prefix, std::move(selected));
        }

        announcements.clear();
        receivedQueueActive[static_cast<std::size_t>(prefix)] = 0;
    }
    activeReceivedPrefixes.clear();
}
