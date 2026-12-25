// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
// Benchmark: replays a recorded Band III IQ capture through the real DAB receiver
// pipeline (paced in real time by a fake librtlsdr) and reports CPU use while a
// DAB+ service plays.
//
// Usage: dab_bench <iq.raw> <frequency_hz> [seconds]
// Needs an ALSA default device (point ALSA_CONFIG_PATH at a null device to run headless).
#include "dab/dab_receiver.h"
#include "sdr_controller.h"

#include <rtl-sdr.h>
#include <dirent.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

struct rtlsdr_dev {
    std::atomic<uint32_t> frequency{0};
    uint32_t rate{0};
    std::atomic<bool> stopped{false};
};

static std::atomic<bool> acquired{false};
static uint32_t g_freq = 0;
static const char* g_iq = nullptr;

extern "C" {
uint32_t rtlsdr_get_device_count() { return 1; }
int rtlsdr_open(rtlsdr_dev_t** dev, uint32_t index) {
    if (index != 0 || acquired.exchange(true)) return -1;
    *dev = new rtlsdr_dev_t;
    return 0;
}
int rtlsdr_close(rtlsdr_dev_t* dev) { delete dev; acquired = false; return 0; }
int rtlsdr_reset_buffer(rtlsdr_dev_t*) { return 0; }
int rtlsdr_set_sample_rate(rtlsdr_dev_t* dev, uint32_t rate) { dev->rate = rate; return 0; }
uint32_t rtlsdr_get_sample_rate(rtlsdr_dev_t* dev) { return dev->rate; }
int rtlsdr_set_center_freq(rtlsdr_dev_t* dev, uint32_t hz) { dev->frequency = hz; return 0; }
uint32_t rtlsdr_get_center_freq(rtlsdr_dev_t* dev) { return dev->frequency; }
int rtlsdr_set_agc_mode(rtlsdr_dev_t*, int) { return 0; }
int rtlsdr_set_tuner_gain_mode(rtlsdr_dev_t*, int) { return 0; }
int rtlsdr_set_tuner_gain(rtlsdr_dev_t*, int) { return 0; }
int rtlsdr_get_tuner_gain(rtlsdr_dev_t*) { return 0; }
int rtlsdr_get_tuner_gains(rtlsdr_dev_t*, int*) { return 0; }
int rtlsdr_cancel_async(rtlsdr_dev_t* dev) { dev->stopped = true; return 0; }
int rtlsdr_read_async(rtlsdr_dev_t* dev, rtlsdr_read_async_cb_t callback,
                      void* user, uint32_t, uint32_t length) {
    std::ifstream iq(g_iq, std::ios::binary);
    std::vector<unsigned char> buffer(length);
    auto next = std::chrono::steady_clock::now();
    while (!dev->stopped) {
        if (dev->frequency == g_freq) {
            if (!iq.read(reinterpret_cast<char*>(buffer.data()), length)) {
                iq.clear();
                iq.seekg(0);
                continue;
            }
        } else {
            std::fill(buffer.begin(), buffer.end(), 128);
        }
        callback(buffer.data(), buffer.size(), user);
        next += std::chrono::microseconds(static_cast<int64_t>(length) * 1000000 / (2 * dev->rate));
        std::this_thread::sleep_until(next);
    }
    return 0;
}
}

static void threadCpu() {
    const double tick = 1.0 / sysconf(_SC_CLK_TCK);
    DIR* d = opendir("/proc/self/task");
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::ifstream f(std::string("/proc/self/task/") + e->d_name + "/stat");
        std::string line;
        std::getline(f, line);
        const auto open = line.find('('), close = line.rfind(')');
        std::istringstream rest(line.substr(close + 2));
        std::string tok;
        unsigned long ut = 0, st = 0;
        for (int i = 3; rest >> tok; ++i) {
            if (i == 14) ut = std::stoul(tok);
            if (i == 15) { st = std::stoul(tok); break; }
        }
        std::printf("  thread %-16s %6.2fs\n", line.substr(open + 1, close - open - 1).c_str(),
                    (ut + st) * tick);
    }
    closedir(d);
}

int main(int argc, char** argv) {
    if (argc < 3) return 64;
    g_iq = argv[1];
    g_freq = std::strtoul(argv[2], nullptr, 10);
    const int seconds = argc > 3 ? std::atoi(argv[3]) : 20;
    SDRController tuner;
    dab::Receiver radio(tuner);
    const auto start = std::chrono::steady_clock::now();
    auto since = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    radio.scan({{"bench", g_freq}});
    for (int i = 0; i < 1000 && radio.state() != dab::Receiver::State::ScanComplete; ++i) {
        radio.update();
        std::this_thread::sleep_for(30ms);
    }
    const auto& list = radio.results();
    // DAB_BENCH_SERVICE (substring of the name) picks the service so that runs of
    // different builds decode the same audio; default is Hitradio Ö3, then any DAB+.
    const char* wanted = std::getenv("DAB_BENCH_SERVICE");
    auto it = wanted ? std::find_if(list.begin(), list.end(), [&](const auto& s) {
                           return s.dab_plus && s.name.find(wanted) != std::string::npos; })
                     : std::find_if(list.begin(), list.end(),
                           [](const auto& s) { return s.service_id == 0xA203 && s.dab_plus; });
    if (it == list.end())
        it = std::find_if(list.begin(), list.end(), [](const auto& s) { return s.dab_plus; });
    std::printf("scan found %zu stations after %.1fs\n", list.size(), since());
    if (it == list.end()) return 2;
    radio.play(*it);
    while (radio.state() != dab::Receiver::State::Playing) {
        radio.update();
        std::this_thread::sleep_for(30ms);
        if (radio.state() == dab::Receiver::State::Error) {
            std::printf("error while starting playback: %s\n", radio.error().c_str());
            return 3;
        }
    }
    std::printf("playing after %.1fs\n", since());
    rusage a{}, b{};
    getrusage(RUSAGE_SELF, &a);
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(seconds)) {
        radio.update();
        std::this_thread::sleep_for(30ms);
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    getrusage(RUSAGE_SELF, &b);
    auto sec = [](timeval t) { return t.tv_sec + t.tv_usec / 1e6; };
    const double user = sec(b.ru_utime) - sec(a.ru_utime), sys = sec(b.ru_stime) - sec(a.ru_stime);
    std::printf("playing %s: %.1fs wall, %.2fs CPU => %.1f%% of one core (user %.2f sys %.2f)\n",
                it->name.c_str(), wall, user + sys, 100 * (user + sys) / wall, user, sys);
    std::printf("context switches: %.0f voluntary/s, %.0f involuntary/s\n",
                (b.ru_nvcsw - a.ru_nvcsw) / wall, (b.ru_nivcsw - a.ru_nivcsw) / wall);
    threadCpu();
    radio.stop();
    return 0;
}
