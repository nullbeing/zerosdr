// Known amateur downlinks for the satellites most people can hear with a
// hand-held antenna. This is a convenience table, not a complete database:
// the operator can always type another frequency, which is remembered per
// satellite in the config file.
#include "sat/frequencies.h"

#include <cctype>
#include <string>

namespace sat {
namespace {

struct Entry {
    const char* token;
    uint32_t hz;
    int mode;
    bool lrpt;
    const char* note;
};

// FM voice / APRS birds first, then the linear (SSB) transponders.
constexpr Entry kTable[] = {
    // --- Meteor-M LRPT weather satellites (digital, decoded by SatDump) ---
    {"METEOR-M2 3", 137900000, 0, true, "LRPT"},
    {"METEOR-M2 4", 137900000, 0, true, "LRPT"},
    {"METEOR-M2 2", 137900000, 0, true, "LRPT"},
    {"METEOR-M 2", 137100000, 0, true, "LRPT"},
    // --- FM ---
    {"ISS", 145800000, 0, false, "ISS voice/APRS"},
    {"ZARYA", 145800000, 0, false, "ISS voice/APRS"},
    {"SO-50", 436795000, 0, false, "FM"},
    {"AO-91", 145960000, 0, false, "FM"},
    {"FOX-1B", 145960000, 0, false, "FM"},
    {"AO-92", 145880000, 0, false, "FM"},
    {"FOX-1D", 145880000, 0, false, "FM"},
    {"AO-85", 145980000, 0, false, "FM"},
    {"FOX-1A", 145980000, 0, false, "FM"},
    {"AO-27", 436795000, 0, false, "FM"},
    {"PO-101", 145900000, 0, false, "FM/SSTV"},
    {"DIWATA-2", 145900000, 0, false, "FM/SSTV"},
    {"TEVEL", 145970000, 0, false, "FM"},
    {"TEVEL2", 145970000, 0, false, "FM"},
    {"TEVEL3", 145970000, 0, false, "FM"},
    {"TEVEL4", 145970000, 0, false, "FM"},
    {"TEVEL5", 145970000, 0, false, "FM"},
    {"TEVEL6", 145970000, 0, false, "FM"},
    {"TEVEL7", 145970000, 0, false, "FM"},
    {"TEVEL8", 145970000, 0, false, "FM"},
    // --- linear transponders (USB downlink) ---
    {"AO-7", 145975000, 1, false, "USB, mode B"},
    {"FO-29", 435800000, 1, false, "USB"},
    {"JAS-2", 435800000, 1, false, "USB"},
    {"RS-44", 435610000, 1, false, "USB"},
    {"XW-2A", 145665000, 1, false, "USB"},
    {"XW-2B", 145725000, 1, false, "USB"},
    {"XW-2C", 145795000, 1, false, "USB"},
    {"XW-2D", 145860000, 1, false, "USB"},
    {"XW-2E", 145890000, 1, false, "USB"},
    {"XW-2F", 145940000, 1, false, "USB"},
    {"CAS-4A", 145855000, 1, false, "USB"},
    {"CAS-4B", 145910000, 1, false, "USB"},
    {"AO-73", 145935000, 1, false, "USB telemetry"},
    {"FUNCUBE-1", 145935000, 1, false, "USB telemetry"},
    {"EO-88", 145939000, 1, false, "USB"},
    {"NAYIF-1", 145939000, 1, false, "USB"},
};

bool isNameChar(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0;
}

// Whole-token search: the pattern may not be glued to another word or digit.
bool hasToken(const std::string& haystack, const std::string& needle) {
    size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string::npos) {
        const bool left_ok = pos == 0 || !isNameChar(haystack[pos - 1]);
        const size_t end = pos + needle.size();
        const bool right_ok =
            end >= haystack.size() || !isNameChar(haystack[end]);
        if (left_ok && right_ok) return true;
        pos = end;
    }
    return false;
}

std::string upper(const std::string& text) {
    std::string out = text;
    for (char& c : out) c = static_cast<char>(std::toupper(
        static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

bool lookupDownlink(const std::string& name, Downlink& out) {
    const std::string up = upper(name);
    for (const Entry& entry : kTable) {
        if (hasToken(up, entry.token)) {
            out.hz = entry.hz;
            out.mode = entry.mode;
            out.lrpt = entry.lrpt;
            out.note = entry.note;
            return true;
        }
    }
    return false;
}

bool isLrptBird(const std::string& name) {
    Downlink downlink;
    return lookupDownlink(name, downlink) && downlink.lrpt;
}

}  // namespace sat
