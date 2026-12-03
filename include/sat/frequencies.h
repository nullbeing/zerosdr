#ifndef SAT_FREQUENCIES_H
#define SAT_FREQUENCIES_H

#include <cstdint>
#include <string>

namespace sat {

struct Downlink {
    uint32_t hz = 0;
    int mode = 0;      // 0 = NFM, 1 = USB, 2 = AM
    bool lrpt = false;  // Meteor-M LRPT digital weather image
    const char* note = "";
};

/** Best-known amateur downlink for a satellite name from the Celestrak
 *  "amateur" group. Names are matched as whole tokens so "AO-7" does not
 *  match "AO-73". Returns false when the name is not in the table. */
bool lookupDownlink(const std::string& name, Downlink& out);

/** True for the Meteor-M LRPT birds, whatever frequency they use. */
bool isLrptBird(const std::string& name);

}  // namespace sat

#endif  // SAT_FREQUENCIES_H
