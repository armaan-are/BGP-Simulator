#pragma once

#include <cstdint>
#include <vector>

enum class Relationship {
    PROVIDER = 0,
    PEER = 1,
    CUSTOMER = 2,
    ORIGIN = 3
};

struct PathData {
    std::uint32_t refcount = 1;
    std::vector<int> path;

    explicit PathData(std::vector<int> initialPath) : path(std::move(initialPath)) {}
};

inline PathData* makePathData(std::vector<int> path) {
    return new PathData(std::move(path));
}

struct Announcement {
    // Path storage is shared across exports; a new path is allocated only when a node installs a route.
    PathData* as_path = nullptr;
    int next_hop_asn;
    Relationship recv_relationship;
    bool rov_invalid = false;

    Announcement() = default;

    Announcement(const Announcement& other)
        : as_path(other.as_path),
          next_hop_asn(other.next_hop_asn),
          recv_relationship(other.recv_relationship),
          rov_invalid(other.rov_invalid) {
        retainPath();
    }

    Announcement(Announcement&& other) noexcept
        : as_path(other.as_path),
          next_hop_asn(other.next_hop_asn),
          recv_relationship(other.recv_relationship),
          rov_invalid(other.rov_invalid) {
        other.as_path = nullptr;
    }

    Announcement& operator=(const Announcement& other) {
        if (this == &other) {
            return *this;
        }

        releasePath();
        as_path = other.as_path;
        next_hop_asn = other.next_hop_asn;
        recv_relationship = other.recv_relationship;
        rov_invalid = other.rov_invalid;
        retainPath();
        return *this;
    }

    Announcement& operator=(Announcement&& other) noexcept {
        if (this == &other) {
            return *this;
        }

        releasePath();
        as_path = other.as_path;
        next_hop_asn = other.next_hop_asn;
        recv_relationship = other.recv_relationship;
        rov_invalid = other.rov_invalid;
        other.as_path = nullptr;
        return *this;
    }

    ~Announcement() {
        releasePath();
    }

private:
    void retainPath() {
        if (as_path != nullptr) {
            ++as_path->refcount;
        }
    }

    void releasePath() {
        if (as_path != nullptr && --as_path->refcount == 0) {
            delete as_path;
        }
        as_path = nullptr;
    }
};
