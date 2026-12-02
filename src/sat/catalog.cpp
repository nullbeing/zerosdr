#include "sat/catalog.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace sat {
namespace {

std::string cacheDir() {
    const char* xdg = std::getenv("XDG_CACHE_HOME");
    std::string base;
    if (xdg && *xdg) {
        base = xdg;
    } else {
        const char* home = std::getenv("HOME");
        base = std::string(home ? home : "/tmp") + "/.cache";
    }
    return base + "/zerosdr/tle";
}

bool shellFetch(const std::string& url, const std::string& path) {
    const std::string tmp = path + ".tmp";
    const std::string cmd = "curl -fsSL --max-time 25 -o '" + tmp + "' '" + url +
                            "' >/dev/null 2>&1";
    if (std::system(cmd.c_str()) != 0) return false;
    struct stat st {};
    if (stat(tmp.c_str(), &st) != 0 || st.st_size < 200) {
        unlink(tmp.c_str());
        return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace

bool updateCatalog(const std::string& group) {
    const std::string dir = cacheDir();
    const std::string mkdir_cmd = "mkdir -p '" + dir + "'";
    if (std::system(mkdir_cmd.c_str()) != 0) return false;
    const std::string path = dir + "/" + group + ".txt";
    const std::string url = "https://celestrak.org/NORAD/elements/gp.php?GROUP=" +
                            group + "&FORMAT=tle";
    return shellFetch(url, path);
}

bool loadCatalog(const std::string& group, bool allow_fetch, Catalog& out,
                 std::string& error) {
    out = Catalog{};
    const std::string dir = cacheDir();
    std::string mkdir_cmd = "mkdir -p '" + dir + "'";
    if (std::system(mkdir_cmd.c_str()) != 0) {
        error = "cannot create cache directory";
        return false;
    }
    const std::string path = dir + "/" + group + ".txt";

    struct stat st {};
    bool have_file = stat(path.c_str(), &st) == 0 && st.st_size > 200;
    const double now = static_cast<double>(time(nullptr));
    const bool stale = !have_file || (now - static_cast<double>(st.st_mtime)) > 24 * 3600;

    if (allow_fetch && stale) {
        const std::string url =
            "https://celestrak.org/NORAD/elements/gp.php?GROUP=" + group +
            "&FORMAT=tle";
        if (shellFetch(url, path)) {
            out.fetched = true;
            have_file = true;
        }
    }

    if (!have_file) {
        error = "no TLE data (check Wi-Fi)";
        return false;
    }
    std::ifstream in(path);
    if (!in) {
        error = "cannot read " + path;
        return false;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    if (!parseTleText(buffer.str(), out.satellites)) {
        error = "TLE file is empty";
        return false;
    }
    if (stat(path.c_str(), &st) == 0) {
        out.updated_unix = static_cast<double>(st.st_mtime);
    }
    return true;
}

bool nextPass(const Satellite& satellite, double lat, double lon, double start,
              double hours, double min_el, Pass& out) {
    constexpr double step = 60.0;
    // Start well before "now" so a pass that is already in progress keeps its
    // real AOS and peak instead of being cut at the current time. MEO birds
    // such as GreenCube can stay up for more than an hour.
    constexpr double warmup = 150.0 * 60.0;
    const double scan_from = start - warmup;
    const int steps = static_cast<int>((hours * 3600.0 + warmup) / step);

    double prev_t = scan_from;
    double prev_el = -90.0;
    bool inside = false;
    double aos = 0.0, aos_az = 0.0;
    double best_el = -90.0, best_t = 0.0, best_az = 0.0;
    double los = 0.0, los_az = 0.0;

    for (int i = 0; i <= steps; ++i) {
        const double t = scan_from + i * step;
        double az = 0.0, el = -90.0, range = 0.0;
        if (!satellite.lookAngles(t, lat, lon, az, el, range)) continue;

        if (!inside && el > 0.0) {
            inside = true;
            aos = prev_el < 0.0 ? prev_t : t;
            aos_az = az;
            best_el = el;
            best_t = t;
            best_az = az;
        } else if (inside) {
            if (el > best_el) {
                best_el = el;
                best_t = t;
                best_az = az;
            }
            if (el <= 0.0) {
                los = t;
                los_az = az;
                inside = false;
                if (best_el >= min_el && los > start) {
                    out.aos = aos;
                    out.los = los;
                    out.aos_az = aos_az;
                    out.los_az = los_az;

                    // Refine the peak to one second around the coarse sample.
                    double peak_el = best_el;
                    double peak_t = best_t;
                    double peak_az = best_az;
                    for (double tt = best_t - step; tt <= best_t + step; tt += 1.0) {
                        double paz = 0.0, pel = -90.0, prange = 0.0;
                        if (!satellite.lookAngles(tt, lat, lon, paz, pel, prange)) continue;
                        if (pel > peak_el) {
                            peak_el = pel;
                            peak_t = tt;
                            peak_az = paz;
                        }
                    }
                    out.tca = peak_t;
                    out.max_el = std::min(90.0, peak_el);
                    out.tca_az = peak_az;
                    return true;
                }
                // Too low or already over: keep scanning for the next one.
                best_el = -90.0;
            }
        }
        prev_t = t;
        prev_el = el;
    }
    return false;
}

}  // namespace sat
