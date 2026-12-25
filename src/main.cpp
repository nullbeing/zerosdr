#include "framebuffer.h"
#include "sdr_controller.h"
#include "ui/sdr_ui_renderer.h"
#include "ui/adsb_ui_renderer.h"
#include "ui/radar_ui_renderer.h"
#include "ui/ais_ui_renderer.h"
#include "ui/aprs_ui_renderer.h"
#include "ui/acars_ui_renderer.h"
#include "ui/fax_ui_renderer.h"
#include "input_handler.h"
#include "audio_output.h"
#include "core/page_manager.h"
#include "core/first_run_guide.h"
#include "pages/sdr_page.h"
#include "pages/adsb_page.h"
#include "pages/spectrum_page.h"
#include "pages/esp_spectrum_page.h"
#include "pages/drones_page.h"
#include "pages/rfi_page.h"
#include "pages/ais_page.h"
#include "pages/aprs_page.h"
#include "pages/acars_page.h"
#include "pages/fax_page.h"
#include "pages/scanner_page.h"
#include "pages/dab_page.h"
#include "pages/settings_page.h"
#include "pages/sat_page.h"
#include "imu_compass.h"
#include "app_config.h"
#include "system_volume.h"
#include "screenshot.h"
#include "version.h"
#include <iostream>
#include <signal.h>
#include <unistd.h>
#include <cstring>
#include <ctime>

static volatile bool running = true;

static PageManager* g_page_manager = nullptr;

void signal_handler(int signum) {
    std::cerr << "\nReceived signal " << signum << ", shutting down..." << std::endl;
    running = false;
    if (g_page_manager) {
        g_page_manager->stop();
    }
}

void print_usage(const char* prog_name) {
    std::cout << "Usage: " << prog_name << " [options]\n"
              << "Options:\n"
              << "  -f <freq>     Set center frequency in Hz (default: 100000000)\n"
              << "  -s <rate>     Set sample rate in Hz (default: 1024000)\n"
              << "  -g <gain>     Set gain in dB (default: auto)\n"
              << "  -d <device>   Set framebuffer device (default: /dev/fb0)\n"
              << "  -k <device>   Set keyboard input device (default: auto-detect)\n"
              << "  -h            Show this help\n";
}

int main(int argc, char* argv[]) {
    // Default parameters
    uint32_t center_freq = 100000000; // 100 MHz
    uint32_t sample_rate = 1024000;   // 1.024 MHz
    int gain = -1;                     // Auto gain
    const char* fb_device = "/dev/fb0";
    const char* kbd_device = nullptr;  // Auto-detect

    AppConfig::instance().load();

    // Restore the volume the operator set in Settings. APPLaunch and other
    // services can raise the sink at startup, so apply it once here.
    {
        const auto& data = AppConfig::instance().data();
        const auto system = data.find("system");
        if (system != data.end() && system->is_object()) {
            const auto volume = system->find("volume");
            if (volume != system->end() && volume->is_number_integer()) {
                const int percent = volume->get<int>();
                if (percent >= 0 && percent <= 100 && systemVolumeInit()) {
                    systemVolumeSet(percent);
                }
            }
        }
    }

    // Parse command line arguments
    int opt;
    while ((opt = getopt(argc, argv, "f:s:g:d:k:h")) != -1) {
        switch (opt) {
            case 'f':
                center_freq = atoi(optarg);
                break;
            case 's':
                sample_rate = atoi(optarg);
                break;
            case 'g':
                gain = atoi(optarg);
                break;
            case 'd':
                fb_device = optarg;
                break;
            case 'k':
                kbd_device = optarg;
                break;
            case 'h':
                print_usage(argv[0]);
                return 0;
            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    // Setup signal handlers
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    std::cout << "ZeroSDR " << ZEROSDR_VERSION_STRING << " - Initializing..." << std::endl;

    // Initialize framebuffer
    Framebuffer fb(fb_device);
    if (!fb.init()) {
        std::cerr << "Failed to initialize framebuffer" << std::endl;
        return 1;
    }
    std::cout << "Framebuffer initialized: " << fb.getWidth() << "x" << fb.getHeight() << std::endl;

    // Initialize UI renderers
    SDRUIRenderer sdr_ui(fb);
    ADSBUIRenderer adsb_ui(fb);
    RadarUIRenderer radar_ui(fb);
    AisUIRenderer ais_ui(fb);
    AprsUIRenderer aprs_ui(fb);
    AcarsUIRenderer acars_ui(fb);
    FaxUIRenderer fax_ui(fb);

    // Initialize keyboard input
    InputHandler input;
    if (!input.init(kbd_device)) {
        std::cerr << "Warning: keyboard input disabled" << std::endl;
    }

    // Try to initialize SDR controller
    SDRController sdr;
    bool sdr_initialized = false;

    // Without a dongle the ESP32 pages still work. One of them then becomes the
    // start page; the RTL-SDR pages keep retrying the dongle when opened.
    bool esp_only = false;

    while (!sdr_initialized && !esp_only && running) {
        if (sdr.init(0)) {
            sdr_initialized = true;
            std::cout << "RTL-SDR device initialized" << std::endl;
            break;
        }

        // SDR initialization failed - show dialog with background UI
        std::cerr << "Failed to initialize RTL-SDR device" << std::endl;

        // Render background UI
        fb.clear(COLOR_BG_DARK);

        // Draw empty spectrum area with grid
        for (int i = 1; i <= 3; i++) {
            int grid_y = SPECTRUM_Y + (i * SPECTRUM_H) / 4;
            for (int gx = 0; gx < 320; gx += 4) {
                fb.drawPixel(gx, grid_y, COLOR_GRID);
                fb.drawPixel(gx + 1, grid_y, COLOR_GRID);
            }
        }

        // Draw ZeroSDR logo
        sdr_ui.drawLogo(0, SPECTRUM_Y);

        // Draw red center frequency indicator
        int center_x = 320 / 2;
        for (int cy = SPECTRUM_Y; cy < SPECTRUM_Y + SPECTRUM_H; cy++) {
            fb.drawPixel(center_x, cy, COLOR_RED);
        }

        // Draw frequency axis
        sdr_ui.drawFreqAxis(center_freq, sample_rate, FREQAXIS_Y, FREQAXIS_H);

        // Draw status bar
        sdr_ui.renderStatusBar(center_freq, sample_rate, gain, nullptr, "--", 0.0f, false, 0.0f, false, false, "AUTO");

        // Draw dialog
        sdr_ui.renderDialog(
            "RTL-SDR Not Found",
            "Check USB permissions / connection",
            "R: Retry | E: ESP32 | Q: Quit"
        );
        fb.update();

        // Wait for use
        bool waiting = true;
        while (waiting && running) {
            usleep(50000);  // 50ms
            AppKeyCode key = input.pollKey();

            switch (key) {
                case APPKEY_R:
                    waiting = false;
                    std::cout << "Retrying RTL-SDR initialization..." << std::endl;
                    break;

                case APPKEY_E:
                    waiting = false;
                    esp_only = true;
                    std::cout << "Continuing with the ESP32 pages" << std::endl;
                    break;

                case APPKEY_SCREENSHOT: {
                    const std::string path = makeScreenshotPath();
                    if (fb.saveScreenshot(path.c_str())) {
                        std::cout << "Screenshot saved: " << path << std::endl;
                    } else {
                        std::cerr << "Screenshot failed" << std::endl;
                    }
                    break;
                }

                case APPKEY_ESC:
                    std::cout << "User cancelled" << std::endl;
                    input.restore();
                    fb.clear(COLOR_BG_DARK);
                    fb.update();
                    return 0;

                default:
                    break;
            }
        }
    }

    if (!sdr_initialized && !esp_only) {
        std::cerr << "Failed to initialize RTL-SDR device" << std::endl;
        return 1;
    }

    // Configure SDR with command-line parameters
    if (sdr_initialized) {
        sdr.setFrequency(center_freq);
        sdr.setSampleRate(sample_rate);
        if (gain >= 0) {
            sdr.setAutoGain(false);
            sdr.setGain(gain);
            sdr.setAGCMode(false);
        } else {
            sdr.setAutoGain(true);
            sdr.setAGCMode(true);
        }

        std::cout << "Frequency: " << center_freq << " Hz" << std::endl;
        std::cout << "Sample rate: " << sample_rate << " Hz" << std::endl;
        std::cout << "Gain: " << (gain >= 0 ? std::to_string(gain) : "auto") << std::endl;

        // Start SDR capture for SDRPage
        sdr.startCapture();
        std::cout << "SDR capture started" << std::endl;
    }

    // Initialize audio output
    AudioOutput audio_output;
    if (!audio_output.init("default", 48000, 1)) {
        std::cerr << "Warning: audio output disabled" << std::endl;
    } else {
        std::cout << "Audio output initialized" << std::endl;
    }

    // Note: SDR capture will be started by SDRPage::onEnter()

    // First-run onboarding guide (keys + observer position).
    if (fb.isInitialized() && input.isReady() && guideShouldShow()) {
        runFirstRunGuide(fb, input);
    }

    // Create PageManager
    PageManager page_manager(fb, input);
    g_page_manager = &page_manager;

    // The first registered page is the start page. Without a dongle that is
    // the analyzer if its ESP32 is connected, else the drones: that page also
    // works with the built-in Bluetooth alone.
    const bool start_with_drones =
        esp_only && espsdr::Device::findPort().empty();
    const auto register_esp_pages = [&] {
        auto analyzer = std::make_unique<EspSpectrumPage>(fb, sdr);
        auto drones = std::make_unique<DronesPage>(fb, sdr);
        if (start_with_drones) {
            page_manager.registerPage(std::move(drones));
            page_manager.registerPage(std::move(analyzer));
        } else {
            page_manager.registerPage(std::move(analyzer));
            page_manager.registerPage(std::move(drones));
        }
    };
    if (esp_only) register_esp_pages();

    // Create and register SDR page
    auto sdr_page = std::make_unique<SDRPage>(fb, sdr, audio_output, sdr_ui, input);
    page_manager.registerPage(std::move(sdr_page));

    // Create and register ADSB page (with radar view integrated)
    // Wideband swept spectrum analyzer (second page, after the SDR view).
    auto spectrum_page =
        std::make_unique<SpectrumPage>(fb, sdr, input);
    page_manager.registerPage(std::move(spectrum_page));

    if (!esp_only) register_esp_pages();

    page_manager.registerPage(std::make_unique<RfiPage>(fb, sdr));

    // One compass instance shared by the ADSB radar and the satellite sky
    // plot, so both rotate with the same heading.
    ImuCompass imu_compass;
    auto adsb_page = std::make_unique<ADSBPage>(fb, sdr, input, adsb_ui, radar_ui,
                                                imu_compass);
    auto* adsb = adsb_page.get();
    page_manager.registerPage(std::move(adsb_page));

    auto ais_page = std::make_unique<AisPage>(fb, sdr, input, ais_ui);
    page_manager.registerPage(std::move(ais_page));

    auto aprs_page = std::make_unique<AprsPage>(fb, sdr, input, aprs_ui);
    page_manager.registerPage(std::move(aprs_page));

    auto acars_page = std::make_unique<AcarsPage>(fb, sdr, input, acars_ui);
    page_manager.registerPage(std::move(acars_page));

    auto fax_page = std::make_unique<FaxPage>(fb, sdr, input, fax_ui);
    page_manager.registerPage(std::move(fax_page));

    page_manager.registerPage(
        std::make_unique<ScannerPage>(fb, sdr, audio_output, input));
    page_manager.registerPage(std::make_unique<DabPage>(fb, sdr, audio_output,
        [adsb] { adsb->releaseReceiver(); }));
    page_manager.registerPage(std::make_unique<SatPage>(fb, sdr, audio_output, imu_compass));
    page_manager.registerPage(std::make_unique<SettingsPage>(fb));

    std::cout << "Starting main loop with " << 14 << " pages..." << std::endl;

    // Run main loop (PageManager handles everything)
    int exit_code = page_manager.run();

    // Cleanup
    std::cout << "Shutting down..." << std::endl;
    input.restore();
    sdr.stopCapture();
    sdr.close();
    fb.clear(COLOR_BG_DARK);
    fb.update();

    return exit_code;
}
