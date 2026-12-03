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
    bool usb;
    const char* note;
};

// FM voice / APRS birds first, then the linear (SSB) transponders.
constexpr Entry kTable[] = {
    // --- FM ---
    {"ISS", 145800000, false, "ISS voice/APRS"},
    {"ZARYA", 145800000, false, "ISS voice/APRS"},
    {"SO-50", 436795000, false, "FM"},
    {"AO-91", 145960000, false, "FM"},
    {"FOX-1B", 145960000, false, "FM"},
    {"AO-92", 145880000, false, "FM"},
    {"FOX-1D", 145880000, false, "FM"},
    {"AO-85", 145980000, false, "FM"},
    {"FOX-1A", 145980000, false, "FM"},
    {"AO-27", 436795000, false, "FM"},
    {"PO-101", 145900000, false, "FM/SSTV"},
    {"DIWATA-2", 145900000, false, "FM/SSTV"},
    {"TEVEL", 145970000, false, "FM"},
    {"TEVEL2", 145970000, false, "FM"},
    {"TEVEL3", 145970000, false, "FM"},
    {"TEVEL4", 145970000, false, "FM"},
    {"TEVEL5", 145970000, false, "FM"},
    {"TEVEL6", 145970000, false, "FM"},
    {"TEVEL7", 145970000, false, "FM"},
    {"TEVEL8", 145970000, false, "FM"},
    // --- linear transponders (USB downlink) ---
    {"AO-7", 145975000, true, "USB, mode B"},
    {"FO-29", 435800000, true, "USB"},
    {"JAS-2", 435800000, true, "USB"},
    {"RS-44", 435610000, true, "USB"},
    {"XW-2A", 145665000, true, "USB"},
    {"XW-2B", 145725000, true, "USB"},
    {"XW-2C", 145795000, true, "USB"},
    {"XW-2D", 145860000, true, "USB"},
    {"XW-2E", 145890000, true, "USB"},
    {"XW-2F", 145940000, true, "USB"},
    {"CAS-4A", 145855000, true, "USB"},
    {"CAS-4B", 145910000, true, "USB"},
    {"AO-73", 145935000, true, "USB telemetry"},
    {"FUNCUBE-1", 145935000, true, "USB telemetry"},
    {"EO-88", 145939000, true, "USB"},
    {"NAYIF-1", 145939000, true, "USB"},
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
            out.usb = entry.usb;
            out.note = entry.note;
            return true;
        }
    }
    return false;
}

}  // namespace sat
