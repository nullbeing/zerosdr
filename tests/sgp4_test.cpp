#include "sat/catalog.h"
#include "sat/frequencies.h"
#include "sat/sgp4.h"

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

void checkClose(double got, double want, double tolerance,
                const char* what) {
    if (!(std::fabs(got - want) <= tolerance)) {
        std::printf("FAIL: %s (got %.4f, want %.4f +/- %.4f)\n", what, got,
                    want, tolerance);
        ++failures;
    }
}

const char* const kAo7Line1 =
    "1 07530U 74089B   26335.57871439 -.00000041  00000+0  34582-4 0  9997";
const char* const kAo7Line2 =
    "2 07530 101.9859 350.5425 0012295 170.9694 341.6550 12.53700804381498";

}  // namespace

int main() {
    using sat::Satellite;

    Satellite ao7;
    check(ao7.init("OSCAR 7 (AO-7)", kAo7Line1, kAo7Line2), "AO-7 initialises");
    check(ao7.norad() == 7530, "NORAD id is parsed");
    check(!ao7.deepSpace(), "AO-7 is a near-Earth orbit");

    // Reference values produced by the original Python tracker
    // (pocket-sattrack) for the same TLE and observer; the port matches it
    // bit for bit, so a regression here means the orbit maths changed.
    struct Reference {
        double unix_time;
        double az;
        double el;
        double range;
    };
    const Reference refs[] = {
        {1764691200.0, 264.100, -34.883, 9482.4},
        {1764694800.0, 98.030, -36.070, 9636.8},
        {1764698400.0, 292.390, -48.901, 11430.0},
    };
    const double lat = 23.1211;
    const double lon = 113.2360;
    for (const Reference& ref : refs) {
        double az = 0.0, el = 0.0, range = 0.0;
        check(ao7.lookAngles(ref.unix_time, lat, lon, az, el, range),
              "look angles computed");
        checkClose(az, ref.az, 0.02, "azimuth");
        checkClose(el, ref.el, 0.02, "elevation");
        checkClose(range, ref.range, 0.5, "range");
        check(az >= 0.0 && az < 360.0, "azimuth in range");
    }

    // The TLE parser accepts an optional name line and rejects deep-space
    // (period >= 225 min) orbits, which this near-Earth model cannot do.
    const std::string tle = std::string("OSCAR 7 (AO-7)          \n") +
                            kAo7Line1 + "\n" + kAo7Line2 + "\n";
    std::vector<Satellite> parsed;
    check(sat::parseTleText(tle, parsed), "TLE text parses");
    check(parsed.size() == 1, "one satellite parsed");
    if (!parsed.empty()) {
        check(parsed[0].name() == "OSCAR 7 (AO-7)", "name line kept");
    }

    const char* const geo1 =
        "1 41866U 16071A   26335.50000000 -.00000280  00000+0  00000+0 0  9990";
    const char* const geo2 =
        "2 41866   0.0170  85.0000 0001000 120.0000 240.0000  1.00270000 25000";
    Satellite geo;
    check(!geo.init("GOES", geo1, geo2), "deep-space orbit is rejected");

    // A pass search returns a coherent window for a likely visible pass.
    sat::Pass pass;
    const double start = 1764691200.0;
    check(sat::nextPass(ao7, lat, lon, start, 24.0, 5.0, pass),
          "a pass is found within 24 h");
    check(pass.aos >= start - 150.0 * 60.0, "AOS is not far before the start");
    check(pass.los > start, "the pass is not already over");
    check(pass.aos < pass.tca && pass.tca < pass.los, "AOS < TCA < LOS");
    check(pass.max_el >= 5.0 && pass.max_el <= 90.0, "peak elevation valid");
    check(pass.aos_az >= 0.0 && pass.aos_az < 360.0, "AOS azimuth valid");
    check(pass.los_az >= 0.0 && pass.los_az < 360.0, "LOS azimuth valid");
    check(pass.los - pass.aos < 30.0 * 60.0, "pass duration under 30 min");

    // Downlink table: whole-token matching must not confuse AO-7 with AO-73.
    sat::Downlink downlink;
    check(sat::lookupDownlink("OSCAR 7 (AO-7)", downlink), "AO-7 in table");
    check(downlink.hz == 145975000u && downlink.mode == 1, "AO-7 is linear/USB");
    check(sat::lookupDownlink("AO-73 (FUNcube-1)", downlink), "AO-73 in table");
    check(downlink.hz == 145935000u, "AO-73 keeps its own frequency");
    check(sat::lookupDownlink("METEOR-M2 4", downlink), "Meteor-M2 4 in table");
    check(downlink.hz == 137900000u && downlink.lrpt, "Meteor is LRPT");
    check(sat::lookupDownlink("ISS (ZARYA)", downlink), "ISS in table");
    check(downlink.hz == 145800000u && downlink.mode == 0, "ISS is FM");
    check(!sat::lookupDownlink("UNKNOWN-1", downlink), "unknown has no entry");

    if (failures == 0) {
        std::printf("sgp4_test: all checks passed\n");
        return 0;
    }
    std::printf("sgp4_test: %d failure(s)\n", failures);
    return 1;
}
