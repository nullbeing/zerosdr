#ifndef SAT_CATALOG_H
#define SAT_CATALOG_H

#include "sat/sgp4.h"

#include <string>
#include <vector>

namespace sat {

struct Catalog {
    std::vector<Satellite> satellites;
    double updated_unix = 0.0;  // file modification time
    bool fetched = false;       // downloaded this run
};

/** Download the fresh TLE file for a Celestrak group (cache only, no parse).
 *
 * Returns false when the download fails; the cached file is left untouched. */
bool updateCatalog(const std::string& group);

/** Load (and optionally download) a Celestrak group such as "amateur".
 *
 * The TLE file is cached in ~/.cache/zerosdr/tle/<group>.txt and refreshed
 * when it is older than 24 hours. `error` receives a short reason on failure. */
bool loadCatalog(const std::string& group, bool allow_fetch, Catalog& out,
                 std::string& error);

/** Predict the next pass (elevation above `min_el`) within `hours`. */
bool nextPass(const Satellite& satellite, double lat, double lon, double start,
              double hours, double min_el, Pass& out);

}  // namespace sat

#endif  // SAT_CATALOG_H
