// client_x86.cpp - recognise which 32-bit client we are running in
#if defined(_M_IX86)
#include "common.h"
#include "client_x86.h"

namespace x86client {

const Profile *detect() {
    static const Profile *cached;
    if (cached) return cached;
    for (const Profile &p : kProfiles) {
        if (mem_matches(p.gcCompareSite, p.gcCompareSig, sizeof p.gcCompareSig)) {
            cached = &p;
            logf("client: %s recognised", p.name);
            return cached;
        }
    }
    return nullptr;
}

} // namespace x86client
#endif
