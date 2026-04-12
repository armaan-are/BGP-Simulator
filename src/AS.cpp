#include "AS.h"

AS::AS(int asn) : asn(asn) {}

AS::AS(int asn) : asn(asn), policy(std::make_unique<BGP>()) {}
