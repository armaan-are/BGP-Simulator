#include "AS.h"
#include "ROV.h"

AS::AS(int asn) : asn(asn), policy(std::make_unique<BGP>()) {}

void AS::enableROV() {
    rovEnabled = true;
    policy = std::make_unique<ROV>();
}
