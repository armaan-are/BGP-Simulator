#include "ROV.h"

bool ROV::shouldAccept(const Announcement& announcement) const {
    return !announcement.rov_invalid;
}
