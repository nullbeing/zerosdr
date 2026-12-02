// Near-Earth SGP4 (Vallado et al., "Revisiting Spacetrack Report #3"), ported
// from the satellite tracker in pocket-sattrack.
#include "sat/sgp4.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace sat {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDeg = kPi / 180.0;

constexpr double kMu = 398600.8;
constexpr double kRe = 6378.135;
constexpr double kXke = 60.0 / std::sqrt(kRe * kRe * kRe / kMu);
constexpr double kJ2 = 0.001082616;
constexpr double kJ3 = -0.00000253881;
constexpr double kJ4 = -0.00000165597;
constexpr double kJ3oj2 = kJ3 / kJ2;
constexpr double kX2o3 = 2.0 / 3.0;
constexpr double kVkmps = kRe * kXke / 60.0;
constexpr double kMinPerDay = 1440.0;

constexpr double kWgs84A = 6378.137;
constexpr double kWgs84F = 1.0 / 298.257223563;

double jday(int year, int mon, int day, int hr, int minute, double sec) {
    return 367.0 * year - std::floor(7.0 * (year + std::floor((mon + 9) / 12.0)) * 0.25) +
           std::floor(275.0 * mon / 9.0) + day + 1721013.5 +
           ((sec / 60.0 + minute) / 60.0 + hr) / 24.0;
}

double unixToJd(double t) { return t / 86400.0 + 2440587.5; }

double gmst(double jd) {
    const double tut1 = (jd - 2451545.0) / 36525.0;
    const double temp = -6.2e-6 * tut1 * tut1 * tut1 + 0.093104 * tut1 * tut1 +
                        (876600.0 * 3600.0 + 8640184.812866) * tut1 + 67310.54841;
    double angle = std::fmod(temp * kDeg / 240.0, kTwoPi);
    if (angle < 0.0) angle += kTwoPi;
    return angle;
}

// TLE "assumed decimal point" fields: " 66816-4" -> 0.66816e-4
double tleFloat(const std::string& field) {
    std::string f = field;
    while (!f.empty() && f.front() == ' ') f.erase(f.begin());
    while (!f.empty() && f.back() == ' ') f.pop_back();
    if (f.empty()) return 0.0;
    double sign = 1.0;
    if (f[0] == '+' || f[0] == '-') {
        if (f[0] == '-') sign = -1.0;
        f.erase(f.begin());
    }
    const size_t minus = f.rfind('-');
    const size_t plus = f.rfind('+');
    size_t k = std::string::npos;
    if (minus != std::string::npos) k = minus;
    if (plus != std::string::npos && (k == std::string::npos || plus > k)) k = plus;
    std::string mant = f;
    int exp = 0;
    if (k != std::string::npos && k > 0) {
        mant = f.substr(0, k);
        exp = std::atoi(f.c_str() + k);
    }
    return sign * std::strtod(("0." + mant).c_str(), nullptr) * std::pow(10.0, exp);
}

bool checksumOk(const std::string& line) {
    if (line.size() < 69) return false;
    int sum = 0;
    for (int i = 0; i < 68; ++i) {
        const char c = line[(size_t)i];
        if (c >= '0' && c <= '9') sum += c - '0';
        else if (c == '-') ++sum;
    }
    const char check = line[68];
    return check >= '0' && check <= '9' && (sum % 10) == (check - '0');
}

void observerEcef(double lat, double lon, double alt_km, double out[3]) {
    const double phi = lat * kDeg;
    const double lam = lon * kDeg;
    const double e2 = kWgs84F * (2.0 - kWgs84F);
    const double n = kWgs84A / std::sqrt(1.0 - e2 * std::sin(phi) * std::sin(phi));
    out[0] = (n + alt_km) * std::cos(phi) * std::cos(lam);
    out[1] = (n + alt_km) * std::cos(phi) * std::sin(lam);
    out[2] = (n * (1.0 - e2) + alt_km) * std::sin(phi);
}

void temeToEcef(const double r[3], double jd, double out[3]) {
    const double g = gmst(jd);
    const double c = std::cos(g);
    const double s = std::sin(g);
    out[0] = c * r[0] + s * r[1];
    out[1] = -s * r[0] + c * r[1];
    out[2] = r[2];
}

void sunEci(double jd, double out[3]) {
    const double n = jd - 2451545.0;
    const double L = std::fmod(280.460 + 0.9856474 * n, 360.0) * kDeg;
    const double g = std::fmod(357.528 + 0.9856003 * n, 360.0) * kDeg;
    const double lam = L + 1.915 * kDeg * std::sin(g) + 0.020 * kDeg * std::sin(2 * g);
    const double eps = (23.439 - 0.0000004 * n) * kDeg;
    out[0] = std::cos(lam);
    out[1] = std::cos(eps) * std::sin(lam);
    out[2] = std::sin(eps) * std::sin(lam);
}

}  // namespace

bool Satellite::init(const std::string& name, const std::string& line1_in,
                     const std::string& line2_in) {
    if (line1_in.size() < 60 || line2_in.size() < 60) return false;
    if (line1_in[0] != '1' || line2_in[0] != '2') return false;
    std::string line1 = line1_in;
    std::string line2 = line2_in;
    while (line1.size() < 69) line1.push_back(' ');
    while (line2.size() < 69) line2.push_back(' ');

    name_ = name;
    if (name_.empty()) name_ = line2.substr(2, 5);
    norad_ = std::atoi(line1.substr(2, 5).c_str());

    const int yy = std::atoi(line1.substr(18, 2).c_str());
    const int year = yy < 57 ? 2000 + yy : 1900 + yy;
    const double doy = std::atof(line1.substr(20, 12).c_str());
    epoch_jd_ = jday(year, 1, 0, 0, 0, 0.0) + doy;

    bstar_ = tleFloat(line1.substr(53, 8));
    inclo_ = std::atof(line2.substr(8, 8).c_str()) * kDeg;
    nodeo_ = std::atof(line2.substr(17, 8).c_str()) * kDeg;
    ecco_ = std::atof(("0." + line2.substr(26, 7)).c_str());
    argpo_ = std::atof(line2.substr(34, 8).c_str()) * kDeg;
    mo_ = std::atof(line2.substr(43, 8).c_str()) * kDeg;
    no_kozai_ = std::atof(line2.substr(52, 11).c_str()) * kTwoPi / kMinPerDay;
    if (no_kozai_ <= 0.0) return false;
    period_min_ = kTwoPi / no_kozai_;
    deep_ = period_min_ >= 225.0;
    if (deep_) return false;
    if (checksumOk(line1) == false && checksumOk(line2) == false) {
        // TLEs from some sources omit checksums; accept them anyway.
    }

    const double ecco = ecco_;
    const double inclo = inclo_;
    const double argpo = argpo_;
    const double mo = mo_;
    const double bstar = bstar_;

    const double ss = 78.0 / kRe + 1.0;
    const double qzms2t = std::pow((120.0 - 78.0) / kRe, 4.0);
    const double cosio = std::cos(inclo);
    const double cosio2 = cosio * cosio;
    const double eccsq = ecco * ecco;
    const double omeosq = 1.0 - eccsq;
    const double rteosq = std::sqrt(omeosq);
    const double ak = std::pow(kXke / no_kozai_, kX2o3);
    double d1 = 0.75 * kJ2 * (3.0 * cosio2 - 1.0) / (rteosq * omeosq);
    double dl = d1 / (ak * ak);
    const double adel =
        ak * (1.0 - dl * dl - dl * (1.0 / 3.0 + 134.0 * dl * dl / 81.0));
    dl = d1 / (adel * adel);
    no_ = no_kozai_ / (1.0 + dl);
    const double ao = std::pow(kXke / no_, kX2o3);
    const double sinio = std::sin(inclo);
    const double po = ao * omeosq;
    const double con42 = 1.0 - 5.0 * cosio2;
    con41_ = -con42 - cosio2 - cosio2;
    const double posq = po * po;
    const double rp = ao * (1.0 - ecco);
    isimp_ = rp < (220.0 / kRe + 1.0);
    double sfour = ss;
    double qzms24 = qzms2t;
    const double perige = (rp - 1.0) * kRe;
    if (perige < 156.0) {
        sfour = perige - 78.0;
        if (perige < 98.0) sfour = 20.0;
        qzms24 = std::pow((120.0 - sfour) / kRe, 4.0);
        sfour = sfour / kRe + 1.0;
    }
    const double pinvsq = 1.0 / posq;
    const double tsi = 1.0 / (ao - sfour);
    eta_ = ao * ecco * tsi;
    const double etasq = eta_ * eta_;
    const double eeta = ecco * eta_;
    const double psisq = std::fabs(1.0 - etasq);
    const double coef = qzms24 * std::pow(tsi, 4.0);
    const double coef1 = coef / std::pow(psisq, 3.5);
    const double cc2 =
        coef1 * no_ *
        (ao * (1.0 + 1.5 * etasq + eeta * (4.0 + etasq)) +
         0.375 * kJ2 * tsi / psisq * con41_ *
             (8.0 + 3.0 * etasq * (8.0 + etasq)));
    cc1_ = bstar * cc2;
    const double cc3 = ecco > 1.0e-4
        ? -2.0 * coef * tsi * kJ3oj2 * no_ * sinio / ecco
        : 0.0;
    x1mth2_ = 1.0 - cosio2;
    cc4_ = 2.0 * no_ * coef1 * ao * omeosq *
           (eta_ * (2.0 + 0.5 * etasq) + ecco * (0.5 + 2.0 * etasq) -
            kJ2 * tsi / (ao * psisq) *
                (-3.0 * con41_ *
                     (1.0 - 2.0 * eeta + etasq * (1.5 - 0.5 * eeta)) +
                 0.75 * x1mth2_ * (2.0 * etasq - eeta * (1.0 + etasq)) *
                     std::cos(2.0 * argpo)));
    cc5_ = 2.0 * coef1 * ao * omeosq *
           (1.0 + 2.75 * (etasq + eeta) + eeta * etasq);
    const double cosio4 = cosio2 * cosio2;
    const double temp1 = 1.5 * kJ2 * pinvsq * no_;
    const double temp2 = 0.5 * temp1 * kJ2 * pinvsq;
    const double temp3 = -0.46875 * kJ4 * pinvsq * pinvsq * no_;
    mdot_ = no_ + 0.5 * temp1 * rteosq * con41_ +
            0.0625 * temp2 * rteosq * (13.0 - 78.0 * cosio2 + 137.0 * cosio4);
    argpdot_ = -0.5 * temp1 * con42 +
               0.0625 * temp2 * (7.0 - 114.0 * cosio2 + 395.0 * cosio4) +
               temp3 * (3.0 - 36.0 * cosio2 + 49.0 * cosio4);
    const double xhdot1 = -temp1 * cosio;
    nodedot_ = xhdot1 + (0.5 * temp2 * (4.0 - 19.0 * cosio2) +
                         2.0 * temp3 * (3.0 - 7.0 * cosio2)) * cosio;
    omgcof_ = bstar * cc3 * std::cos(argpo);
    xmcof_ = ecco > 1.0e-4 ? -kX2o3 * coef * bstar / (ecco * eta_) : 0.0;
    nodecf_ = 3.5 * omeosq * xhdot1 * cc1_;
    t2cof_ = 1.5 * cc1_;
    const double den = std::fabs(cosio + 1.0) > 1.5e-12 ? 1.0 + cosio : 1.5e-12;
    xlcof_ = -0.25 * kJ3oj2 * sinio * (3.0 + 5.0 * cosio) / den;
    aycof_ = -0.5 * kJ3oj2 * sinio;
    delmo_ = std::pow(1.0 + eta_ * std::cos(mo), 3.0);
    sinmao_ = std::sin(mo);
    x7thm1_ = 7.0 * cosio2 - 1.0;
    if (!isimp_) {
        const double cc1sq = cc1_ * cc1_;
        d2_ = 4.0 * ao * tsi * cc1sq;
        const double temp = d2_ * tsi * cc1_ / 3.0;
        d3_ = (17.0 * ao + sfour) * temp;
        d4_ = 0.5 * temp * ao * tsi * (221.0 * ao + 31.0 * sfour) * cc1_;
        t3cof_ = d2_ + 2.0 * cc1sq;
        t4cof_ = 0.25 * (3.0 * d3_ + cc1_ * (12.0 * d2_ + 10.0 * cc1sq));
        t5cof_ = 0.2 * (3.0 * d4_ + 12.0 * cc1_ * d3_ + 6.0 * d2_ * d2_ +
                        15.0 * cc1sq * (2.0 * d2_ + cc1sq));
    }
    return true;
}

double Satellite::tsince(double unix_time) const {
    return (unixToJd(unix_time) - epoch_jd_) * kMinPerDay;
}

void Satellite::propagate(double t, double r[3], double v[3]) const {
    const double xmdf = mo_ + mdot_ * t;
    const double argpdf = argpo_ + argpdot_ * t;
    const double nodedf = nodeo_ + nodedot_ * t;
    double argpm = argpdf;
    double mm = xmdf;
    const double t2 = t * t;
    double nodem = nodedf + nodecf_ * t2;
    double tempa = 1.0 - cc1_ * t;
    double tempe = bstar_ * cc4_ * t;
    double templ = t2cof_ * t2;
    if (!isimp_) {
        const double delomg = omgcof_ * t;
        const double delm =
            xmcof_ * (std::pow(1.0 + eta_ * std::cos(xmdf), 3.0) - delmo_);
        const double temp = delomg + delm;
        mm = xmdf + temp;
        argpm = argpdf - temp;
        const double t3 = t2 * t;
        const double t4 = t3 * t;
        tempa = tempa - d2_ * t2 - d3_ * t3 - d4_ * t4;
        tempe = tempe + bstar_ * cc5_ * (std::sin(mm) - sinmao_);
        templ = templ + t3cof_ * t3 + t4 * (t4cof_ + t * t5cof_);
    }
    const double am = std::pow(kXke / no_, kX2o3) * tempa * tempa;
    const double nm = kXke / std::pow(am, 1.5);
    double em = ecco_ - tempe;
    if (em < 1.0e-6) em = 1.0e-6;
    mm += no_ * templ;
    double xlm = mm + argpm + nodem;
    nodem = std::fmod(nodem, kTwoPi);
    argpm = std::fmod(argpm, kTwoPi);
    xlm = std::fmod(xlm, kTwoPi);
    mm = std::fmod(xlm - argpm - nodem, kTwoPi);

    const double sinim = std::sin(inclo_);
    const double cosim = std::cos(inclo_);
    const double axnl = em * std::cos(argpm);
    double temp = 1.0 / (am * (1.0 - em * em));
    const double aynl = em * std::sin(argpm) + temp * aycof_;
    const double xl = mm + argpm + nodem + temp * xlcof_ * axnl;
    const double u = std::fmod(xl - nodem, kTwoPi);
    double eo1 = u;
    for (int i = 0; i < 10; ++i) {
        const double sineo1 = std::sin(eo1);
        const double coseo1 = std::cos(eo1);
        double tem5 = 1.0 - coseo1 * axnl - sineo1 * aynl;
        tem5 = (u - aynl * coseo1 + axnl * sineo1 - eo1) / tem5;
        if (tem5 > 0.95) tem5 = 0.95;
        if (tem5 < -0.95) tem5 = -0.95;
        eo1 += tem5;
        if (std::fabs(tem5) < 1.0e-12) break;
    }
    const double sineo1 = std::sin(eo1);
    const double coseo1 = std::cos(eo1);
    const double ecose = axnl * coseo1 + aynl * sineo1;
    const double esine = axnl * sineo1 - aynl * coseo1;
    const double el2 = axnl * axnl + aynl * aynl;
    const double pl = am * (1.0 - el2);
    const double rl = am * (1.0 - ecose);
    const double rdotl = std::sqrt(am) * esine / rl;
    const double rvdotl = std::sqrt(pl) / rl;
    const double betal = std::sqrt(1.0 - el2);
    temp = esine / (1.0 + betal);
    const double sinu = am / rl * (sineo1 - aynl - axnl * temp);
    const double cosu = am / rl * (coseo1 - axnl + aynl * temp);
    double su = std::atan2(sinu, cosu);
    const double sin2u = (cosu + cosu) * sinu;
    const double cos2u = 1.0 - 2.0 * sinu * sinu;
    temp = 1.0 / pl;
    const double temp1 = 0.5 * kJ2 * temp;
    const double temp2 = temp1 * temp;
    const double mrt =
        rl * (1.0 - 1.5 * temp2 * betal * con41_) + 0.5 * temp1 * x1mth2_ * cos2u;
    su = su - 0.25 * temp2 * x7thm1_ * sin2u;
    const double xnode = nodem + 1.5 * temp2 * cosim * sin2u;
    const double xinc = inclo_ + 1.5 * temp2 * cosim * sinim * cos2u;
    const double mvt = rdotl - nm * temp1 * x1mth2_ * sin2u / kXke;
    const double rvdot =
        rvdotl + nm * temp1 * (x1mth2_ * cos2u + 1.5 * con41_) / kXke;
    const double sinsu = std::sin(su);
    const double cossu = std::cos(su);
    const double snod = std::sin(xnode);
    const double cnod = std::cos(xnode);
    const double sini = std::sin(xinc);
    const double cosi = std::cos(xinc);
    const double xmx = -snod * cosi;
    const double xmy = cnod * cosi;
    const double ux = xmx * sinsu + cnod * cossu;
    const double uy = xmy * sinsu + snod * cossu;
    const double uz = sini * sinsu;
    const double vx = xmx * cossu - cnod * sinsu;
    const double vy = xmy * cossu - snod * sinsu;
    const double vz = sini * cossu;
    r[0] = ux * (mrt * kRe);
    r[1] = uy * (mrt * kRe);
    r[2] = uz * (mrt * kRe);
    v[0] = (ux * mvt + vx * rvdot) * kVkmps;
    v[1] = (uy * mvt + vy * rvdot) * kVkmps;
    v[2] = (uz * mvt + vz * rvdot) * kVkmps;
}

bool Satellite::lookAngles(double unix_time, double lat, double lon,
                           double& az, double& el, double& range) const {
    const double jd = unixToJd(unix_time);
    double r[3];
    double v[3];
    propagate(tsince(unix_time), r, v);
    if (!std::isfinite(r[0])) return false;
    double ecef[3];
    temeToEcef(r, jd, ecef);
    double obs[3];
    observerEcef(lat, lon, 0.0, obs);
    const double d[3] = {ecef[0] - obs[0], ecef[1] - obs[1], ecef[2] - obs[2]};
    const double phi = lat * kDeg;
    const double lam = lon * kDeg;
    const double sp = std::sin(phi), cp = std::cos(phi);
    const double sl = std::sin(lam), cl = std::cos(lam);
    const double e = -sl * d[0] + cl * d[1];
    const double n = -sp * cl * d[0] - sp * sl * d[1] + cp * d[2];
    const double u = cp * cl * d[0] + cp * sl * d[1] + sp * d[2];
    range = std::sqrt(e * e + n * n + u * u);
    if (range < 1e-9) return false;
    az = std::fmod(std::atan2(e, n) / kDeg + 360.0, 360.0);
    el = std::asin(std::max(-1.0, std::min(1.0, u / range))) / kDeg;
    return true;
}

bool Satellite::sunlit(double unix_time) const {
    const double jd = unixToJd(unix_time);
    double r[3];
    double v[3];
    propagate(tsince(unix_time), r, v);
    double s[3];
    sunEci(jd, s);
    const double dot = r[0] * s[0] + r[1] * s[1] + r[2] * s[2];
    const double len2 = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
    const double perp = std::sqrt(std::max(0.0, len2 - dot * dot));
    return dot > 0.0 || perp > kRe;
}

bool parseTleText(const std::string& text, std::vector<Satellite>& out) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = text.find('\n', start);
        std::string line = text.substr(start, end == std::string::npos
                                                 ? std::string::npos
                                                 : end - start);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        lines.push_back(line);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
        if (lines[i].size() >= 2 && lines[i][0] == '1' && lines[i][1] == ' ') {
            if (!(lines[i + 1].size() >= 2 && lines[i + 1][0] == '2' &&
                  lines[i + 1][1] == ' ')) {
                continue;
            }
            std::string name;
            if (i > 0 && !(lines[i - 1].size() >= 2 &&
                           (lines[i - 1][0] == '1' || lines[i - 1][0] == '2') &&
                           lines[i - 1][1] == ' ')) {
                name = lines[i - 1];
            }
            Satellite s;
            if (s.init(name, lines[i], lines[i + 1])) out.push_back(s);
            ++i;
        }
    }
    return !out.empty();
}

}  // namespace sat
