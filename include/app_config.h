#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <nlohmann/json.hpp>

#include <string>

// Single JSON configuration for the whole application:
//   $HOME/.config/zerosdr/config.json
//
// Sections:
//   system   - guide_show
//   sdr      - deemphasis_us, audio_agc, fft_size, sample_rate, theme
//   spectrum - configured, start_hz, stop_hz, max_hold_decay_db_s
//   scanner  - start_hz, stop_hz, raster_hz, preset, mode, threshold_db,
//              hang_index, gain_tenths, lockouts, all_mode,
//              user_presets [{name, start_hz, stop_hz, mode, raster_hz}]
//   adsb     - observer_latitude, observer_longitude, manual_override
//   ais      - udp_export, udp_host, udp_port (NMEA 0183 feed)
//   dab      - stations found by the DAB/DAB+ receiver
//   imu      - enabled, heading_up, offset_deg, invert (radar compass)
//   esp32    - frequency_mhz, span_hz, gain (-1 = auto), peak_detector,
//              max_hold, overlay, port ("" = auto-detect)
//   drones   - port of the Remote ID receiver ("" = auto-detect),
//              bluetooth (also scan with the built-in adapter)
//   map      - enabled, provider, url_template, proxy, dim, cache_hours
//   ui       - theme (modern | retro: paper mode for the text pages)
//
// On first load the legacy sdr_settings.json / spectrum_range.txt /
// adsb_config.json / guide.json files are imported once.
class AppConfig {
public:
    static AppConfig& instance();

    void load();
    bool save();

    nlohmann::json& data() { return data_; }
    const nlohmann::json& data() const { return data_; }

    const std::string& path() const { return path_; }

private:
    AppConfig();

    void setDefaults();
    void migrateLegacyFiles();

    nlohmann::json data_ = nlohmann::json::object();
    std::string path_;
};

#endif  // APP_CONFIG_H
