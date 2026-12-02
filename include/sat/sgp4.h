#ifndef SAT_SGP4_H
#define SAT_SGP4_H

#include <string>
#include <vector>

namespace sat {

/** One predicted pass over the observer. Times are Unix seconds (UTC). */
struct Pass {
    double aos = 0.0;
    double tca = 0.0;
    double los = 0.0;
    double aos_az = 0.0;
    double tca_az = 0.0;
    double los_az = 0.0;
    double max_el = 0.0;
};

/** Near-Earth SGP4 (Vallado) for one TLE. Deep-space orbits are rejected. */
class Satellite {
public:
    bool init(const std::string& name, const std::string& line1,
              const std::string& line2);

    const std::string& name() const { return name_; }
    int norad() const { return norad_; }
    bool deepSpace() const { return deep_; }

    /** Azimuth/elevation (degrees) and range (km) as seen from the observer. */
    bool lookAngles(double unix_time, double lat, double lon,
                    double& az, double& el, double& range) const;

    /** True when the satellite is in sunlight (cylindrical shadow model). */
    bool sunlit(double unix_time) const;

private:
    void propagate(double tsince_min, double r[3], double v[3]) const;
    double tsince(double unix_time) const;

    std::string name_;
    int norad_ = 0;
    double epoch_jd_ = 0.0;
    double bstar_ = 0.0;
    double inclo_ = 0.0, nodeo_ = 0.0, ecco_ = 0.0, argpo_ = 0.0, mo_ = 0.0;
    double no_kozai_ = 0.0, period_min_ = 0.0, no_ = 0.0;
    bool deep_ = false;
    bool isimp_ = false;
    double con41_ = 0.0, cc1_ = 0.0, cc4_ = 0.0, cc5_ = 0.0;
    double d2_ = 0.0, d3_ = 0.0, d4_ = 0.0;
    double delmo_ = 0.0, eta_ = 0.0, argpdot_ = 0.0, omgcof_ = 0.0;
    double sinmao_ = 0.0, t2cof_ = 0.0, t3cof_ = 0.0, t4cof_ = 0.0, t5cof_ = 0.0;
    double x1mth2_ = 0.0, x7thm1_ = 0.0, mdot_ = 0.0, nodedot_ = 0.0;
    double xlcof_ = 0.0, aycof_ = 0.0, nodecf_ = 0.0, xmcof_ = 0.0;
};

/** Parse a two- or three-line TLE file (name line optional). */
bool parseTleText(const std::string& text, std::vector<Satellite>& out);

}  // namespace sat

#endif  // SAT_SGP4_H
