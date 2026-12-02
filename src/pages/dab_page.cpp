// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
#include "pages/dab_page.h"

#include "app_config.h"
#include "audio_output.h"
#include "sdr_controller.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace {
using State = dab::Receiver::State;
using Json = nlohmann::json;
using namespace std::chrono_literals;
}  // namespace

DabPage::DabPage(Framebuffer& fb, SDRController& sdr, AudioOutput& shared_audio,
                 std::function<void()> release_adsb)
    : fb_(fb), sdr_(sdr), shared_audio_(shared_audio), release_adsb_(std::move(release_adsb)),
      ui_(fb), receiver_(sdr) {}

bool DabPage::init() {
    loadStations();
    if (!font_.load("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 12)) {
        loadDefaultUiFont(font_, 12);
    }
    return true;
}

void DabPage::cleanup() { receiver_.stop(); }

void DabPage::onEnter() {
    sdr_.close();
    status_.clear();
    submitting_frequency_ = false;
    render();
}

void DabPage::onExit() {
    receiver_.stop();
    playing_ = -1;
    if (restore_audio_) {
        shared_audio_.init("default", 48000, 1);
        restore_audio_ = false;
    }
}

void DabPage::startScan(uint32_t frequency_hz) {
    release_adsb_();
    playing_ = -1;
    manual_hz_ = frequency_hz;
    status_.clear();
    if (frequency_hz) {
        receiver_.scan({{dab::channelLabel(frequency_hz), frequency_hz}});
    } else {
        receiver_.scan(dab::scanChannels());
    }
}

void DabPage::finishScan(bool complete) {
    const auto& found = receiver_.results();
    if (complete && manual_hz_ == 0) stations_.clear();
    if (complete && manual_hz_ != 0) {
        stations_.erase(std::remove_if(stations_.begin(), stations_.end(), [&](const auto& station) {
            return station.frequency_hz == manual_hz_;
        }), stations_.end());
    }
    for (const auto& station : found) {
        auto prior = std::find_if(stations_.begin(), stations_.end(), [&](const auto& other) {
            return std::tie(station.frequency_hz, station.ensemble_id, station.service_id) ==
                   std::tie(other.frequency_hz, other.ensemble_id, other.service_id);
        });
        if (prior == stations_.end()) stations_.push_back(station);
        else *prior = station;
    }
    std::sort(stations_.begin(), stations_.end(), [](const auto& a, const auto& b) {
        return std::tie(a.name, a.frequency_hz, a.service_id) < std::tie(b.name, b.frequency_hz, b.service_id);
    });
    selected_ = 0;
    const auto count = std::to_string(found.size());
    status_ = complete ? "Scan complete / " + count + " found" : "Scan stopped / " + count + " found";
    receiver_.stop();
    if (complete || !found.empty()) saveStations();
}

void DabPage::playSelection() {
    if (stations_.empty()) return;
    release_adsb_();
    if (shared_audio_.isOpen()) {
        restore_audio_ = true;
        shared_audio_.close(false);
    }
    playing_ = selected_;
    status_.clear();
    receiver_.play(stations_[selected_]);
}

void DabPage::update(float) {
    receiver_.update();
    if (receiver_.state() == State::ScanComplete) finishScan(true);
    if (receiver_.state() == State::Error) playing_ = -1;
    const auto now = std::chrono::steady_clock::now();
    if (now - last_render_ >= 100ms) {
        last_render_ = now;
        render();
    }
}

bool DabPage::handleFrequencyInput(AppKeyCode key) {
    if (key == APPKEY_ESC) {
        submitting_frequency_ = false;
    } else if (key == APPKEY_BACKSPACE) {
        if (!frequency_input_.empty()) frequency_input_.pop_back();
    } else if (key == APPKEY_ENTER) {
        const auto hz = dab::parseMHz(frequency_input_);
        if (hz) {
            submitting_frequency_ = false;
            startScan(hz);
        } else {
            status_ = "Enter MHz, from 24 to 1766.";
        }
    } else if (frequency_input_.size() < 11) {
        if (key >= APPKEY_0 && key <= APPKEY_9) {
            frequency_input_ += static_cast<char>('0' + key - APPKEY_0);
        } else if (key == APPKEY_DOT && frequency_input_.find('.') == std::string::npos) {
            frequency_input_ += '.';
        } else {
            return false;
        }
    }
    return true;
}

bool DabPage::handleInput(AppKeyCode key) {
    if (submitting_frequency_) return handleFrequencyInput(key);
    const State state = receiver_.state();
    if (state == State::Scanning) {
        if (key == APPKEY_SPACE || key == APPKEY_ESC || key == APPKEY_S) {
            finishScan(false);
            return true;
        }
        return false;
    }
    switch (key) {
        case APPKEY_S: startScan(); break;
        case APPKEY_M:
            frequency_input_.clear();
            status_.clear();
            submitting_frequency_ = true;
            break;
        case APPKEY_UP: selected_ = std::max(0, selected_ - 1); break;
        case APPKEY_DOWN:
            if (selected_ + 1 < static_cast<int>(stations_.size())) ++selected_;
            break;
        case APPKEY_ENTER: playSelection(); break;
        case APPKEY_SPACE:
        case APPKEY_ESC:
            if (key == APPKEY_ESC && playing_ < 0) {
                return false;  // nothing playing: ESC opens the page menu
            }
            receiver_.stop();
            playing_ = -1;
            status_.clear();
            break;
        default: return false;
    }
    return true;
}

namespace {
// Remove one UTF-8 code point from the end (never split a multibyte glyph).
void popCodepoint(std::string& text) {
    while (!text.empty()) {
        const unsigned char c = static_cast<unsigned char>(text.back());
        text.pop_back();
        if ((c & 0xC0) != 0x80) break;
    }
}
}  // namespace

void DabPage::drawLabel(int x, int y, int width, const std::string& text, uint16_t color) {
    if (font_.valid()) {
        std::string shown = text;
        if (width > 0 && font_.textWidth(shown.c_str()) > width) {
            while (!shown.empty() &&
                   font_.textWidth((shown + "..").c_str()) > width) {
                popCodepoint(shown);
            }
            shown += "..";
        }
        font_.draw(fb_, x, y + 10, shown.c_str(), color, 255, width);
    } else {
        std::string ascii;
        for (unsigned char c : text) {
            if (c >= 0x20 && c <= 0x7E) ascii += static_cast<char>(c);
            if (c >= 0xC0) ascii += '?';
        }
        ui_.drawText(x, y + 2, ascii.substr(0, std::max(0, width / 7)).c_str(), color);
    }
}

void DabPage::render() {
    const int width = fb_.getWidth();
    const int height = fb_.getHeight();
    const State state = receiver_.state();
    fb_.clear(COLOR_BG_DARK);
    fb_.fillRect(0, 0, width, 21, COLOR_STATUSBAR);
    drawLabel(7, 4, width - 14, "DAB+ Digital Radio", COLOR_SPECTRUM);

    const char* keys = "S Scan  M MHz  Enter Play  Space Stop";
    if (submitting_frequency_) {
        drawLabel(7, 27, width - 14, "Scan one frequency (MHz)", COLOR_WHITE);
        drawLabel(7, 51, width - 14, frequency_input_ + "_", COLOR_SPECTRUM);
        drawLabel(7, 73, width - 14, status_, COLOR_TEXT_BRIGHT);
        keys = "Enter Scan  Esc Back";
    } else if (state == State::Scanning) {
        const auto& channel = receiver_.channel();
        const auto position = receiver_.scanIndex() + 1;
        const auto total = receiver_.scanSize();
        drawLabel(7, 27, width - 14, "Scanning " + channel.name + " / " +
                  dab::formatMHz(channel.frequency_hz) + " MHz", COLOR_WHITE);
        ui_.drawProgressBar(7, 47, width - 14, 8, static_cast<float>(position - 1) / total, COLOR_SPECTRUM);
        drawLabel(7, 65, width - 14, std::to_string(position) + " / " + std::to_string(total) +
                  " blocks    " + std::to_string(receiver_.results().size()) + " stations", COLOR_TEXT_BRIGHT);
        keys = "Space or Esc Stop Scan";
    } else {
        std::string message = status_.empty() ? std::to_string(stations_.size()) + " stations" : status_;
        uint16_t color = COLOR_TEXT_BRIGHT;
        if (state == State::Error) {
            message = receiver_.error();
            color = COLOR_RED;
        } else if (playing_ >= 0) {
            const auto& station = stations_[playing_];
            message = (state == State::Playing ? "Playing / " : "Tuning / ") + station.name;
            color = COLOR_SPECTRUM;
        }
        drawLabel(7, 27, width - 14, message, color);
        if (stations_.empty()) {
            drawLabel(7, 55, width - 14, "Press S to find local stations", COLOR_TEXT_DIM);
        } else {
            constexpr int row_height = 17;
            constexpr int top = 45;
            const int rows = std::max(1, (height - top - 16) / row_height);
            const int first = std::max(0, selected_ - rows + 1);
            for (int row = 0; row < rows && first + row < static_cast<int>(stations_.size()); ++row) {
                const int index = first + row;
                const int y = top + row * row_height;
                const auto& station = stations_[index];
                if (index == selected_) fb_.fillRect(3, y, width - 6, row_height, COLOR_SELECTED);
                drawLabel(7, y + 2, width - 113, station.name, index == playing_ ? COLOR_GREEN : COLOR_WHITE);
                const auto info = dab::channelLabel(station.frequency_hz) + (station.dab_plus ? " DAB+" : " DAB");
                drawLabel(width - 101, y + 2, 95, info, COLOR_TEXT_BRIGHT);
            }
        }
    }
    fb_.fillRect(0, height - 16, width, 16, COLOR_STATUSBAR);
    ui_.drawText(7, height - 12, keys, COLOR_TEXT_BRIGHT);
    fb_.update();
}

void DabPage::loadStations() {
    const auto& settings = AppConfig::instance().data();
    const auto dab = settings.find("dab");
    if (dab == settings.end() || !dab->is_object()) return;
    const auto list = dab->find("stations");
    if (list == dab->end() || !list->is_array()) return;
    for (const auto& entry : *list) {
        try {
            auto hz = entry.at("frequency_hz").get<uint32_t>();
            auto sid = entry.at("service_id").get<uint32_t>();
            auto eid = entry.at("ensemble_id").get<uint16_t>();
            if (hz < 24000000 || hz > 1766000000 || sid == 0 || eid == 0) continue;
            stations_.push_back({hz, sid, eid, entry.at("name").get<std::string>(),
                                 entry.value("ensemble", ""), entry.at("dab_plus").get<bool>()});
        } catch (const Json::exception&) {
            continue;
        }
    }
}

void DabPage::saveStations() {
    auto list = Json::array();
    for (const auto& station : stations_) {
        list.push_back({{"frequency_hz", station.frequency_hz}, {"service_id", station.service_id},
                        {"ensemble_id", station.ensemble_id}, {"name", station.name},
                        {"ensemble", station.ensemble}, {"dab_plus", station.dab_plus}});
    }
    auto& config = AppConfig::instance();
    // Replace invalid broadcast UTF-8 before storing it in the shared config.
    config.data()["dab"] = {{"stations", Json::parse(list.dump(-1, ' ', false, Json::error_handler_t::replace))}};
    if (!config.save()) status_ += " / Save failed";
}
