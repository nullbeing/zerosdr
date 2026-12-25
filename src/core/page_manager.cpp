#include "core/page_manager.h"

#include "ui/ui_theme.h"
#include "screenshot.h"
#include "system_volume.h"
#include "font.h"
#include <iostream>
#include <sys/time.h>
#include <unistd.h>
#include "app_config.h"

#include <algorithm>
#include <cmath>
#include <cstring>

PageManager::PageManager(Framebuffer& fb, InputHandler& input)
    : fb_(fb), input_(input), current_page_index_(0), running_(false) {
    gettimeofday(&last_update_time_, nullptr);
}

PageManager::~PageManager() {
    // Cleanup all pages
    if (!pages_.empty() && current_page_index_ < pages_.size()) {
        if (!page_exited_) pages_[current_page_index_]->onExit();
        pages_[current_page_index_]->cleanup();
    }
}

void PageManager::registerPage(std::unique_ptr<IPage> page) {
    if (!page) {
        std::cerr << "PageManager: Cannot register null page" << std::endl;
        return;
    }

    std::cout << "PageManager: Registering page '" << page->getName() << "'" << std::endl;

    // Initialize the page
    if (!page->init()) {
        std::cerr << "PageManager: Failed to initialize page '" << page->getName() << "'" << std::endl;
        return;
    }

    pages_.push_back(std::move(page));

    // If this is the first page, activate it
    if (pages_.size() == 1) {
        current_page_index_ = 0;
        pages_[0]->onEnter();
        std::cout << "PageManager: Activated first page '" << pages_[0]->getName() << "'" << std::endl;
    }
}

bool PageManager::switchToPage(const std::string& page_name) {
    // Find page by name
    for (size_t i = 0; i < pages_.size(); i++) {
        if (page_name == pages_[i]->getName()) {
            if (i != current_page_index_) {
                transitionToPage(i);
            }
            return true;
        }
    }

    std::cerr << "PageManager: Page '" << page_name << "' not found" << std::endl;
    return false;
}

void PageManager::nextPage() {
    if (pages_.empty()) return;

    size_t next_index = (current_page_index_ + 1) % pages_.size();
    transitionToPage(next_index);
}

void PageManager::previousPage() {
    if (pages_.empty()) return;

    size_t prev_index = (current_page_index_ + pages_.size() - 1) % pages_.size();
    transitionToPage(prev_index);
}

IPage* PageManager::getCurrentPage() const {
    if (pages_.empty() || current_page_index_ >= pages_.size()) {
        return nullptr;
    }
    return pages_[current_page_index_].get();
}

const char* PageManager::getCurrentPageName() const {
    IPage* page = getCurrentPage();
    return page ? page->getName() : "";
}

int PageManager::run() {
    if (pages_.empty()) {
        std::cerr << "PageManager: No pages registered" << std::endl;
        return 1;
    }

    std::cout << "PageManager: Starting main loop with " << pages_.size() << " page(s)" << std::endl;
    running_ = true;
    gettimeofday(&last_update_time_, nullptr);

    // The launcher (or a freshly created sink) can raise the volume a second
    // or two after the app starts, so restore the operator's level late
    // enough to win that race.
    bool volume_restore_pending = true;
    struct timeval volume_restore_at;
    gettimeofday(&volume_restore_at, nullptr);
    volume_restore_at.tv_sec += 3;

    while (running_) {
        float delta_time = calculateDeltaTime();

        if (volume_restore_pending) {
            struct timeval now;
            gettimeofday(&now, nullptr);
            if (now.tv_sec > volume_restore_at.tv_sec ||
                (now.tv_sec == volume_restore_at.tv_sec &&
                 now.tv_usec >= volume_restore_at.tv_usec)) {
                volume_restore_pending = false;
                const auto& data = AppConfig::instance().data();
                const auto system = data.find("system");
                if (system != data.end() && system->is_object()) {
                    const auto volume = system->find("volume");
                    if (volume != system->end() && volume->is_number_integer()) {
                        const int percent = volume->get<int>();
                        if (percent >= 0 && percent <= 100 && systemVolumeInit()) {
                            if (systemVolumeSet(percent) >= 0) {
                                std::cout << "PageManager: restored volume "
                                          << percent << "%" << std::endl;
                            }
                        }
                    }
                }
            }
        }

        // Handle input
        AppKeyCode key = input_.pollKey();

        // Fn+P works on every page and over every overlay. Swallow the key
        // here and save once the frame below has been rendered.
        if (key == APPKEY_SCREENSHOT) {
            screenshot_requested_ = true;
            key = APPKEY_NONE;
        }

        // ESC is handled globally: a tap goes back to the page (the page
        // decides whether that means closing a help/detail view or nothing),
        // and only a long press shows the exit progress prompt. The prompt is
        // deliberately delayed so a quick tap cannot flash the dim overlay.

        // Global volume keys stay live even while the page menu is open.
        if (key == APPKEY_V || key == APPKEY_C) {
            if (!volume_key_pending_) {
                // Read the live value so a change made from the launcher does
                // not look like a reaction to this key press.
                const int current = systemVolumeRefresh();
                volume_key_before_ =
                    current >= 0 ? current : systemVolumePercent();
                volume_key_pending_ = true;
            }
            volume_key_delta_ += (key == APPKEY_V) ? 10 : -10;
            gettimeofday(&volume_key_deadline_, nullptr);
            volume_key_deadline_.tv_usec += 300000;
            if (volume_key_deadline_.tv_usec >= 1000000) {
                volume_key_deadline_.tv_usec -= 1000000;
                volume_key_deadline_.tv_sec += 1;
            }
        }

        if (page_menu_open_) {
            // The menu owns the key while it is up; the page below is frozen.
            handlePageMenuInput(key);
        } else {
            if (key == APPKEY_ESC && !exit_hold_active_) {
                exit_hold_active_ = true;
                exit_prompt_shown_ = false;
                gettimeofday(&exit_hold_start_, nullptr);
            }

            // Check for global page-switching keys
            if (key == APPKEY_ESC) {
                // Swallow the press; the release (tap) or the hold is handled
                // after the page update.
            } else if (!exit_hold_active_ && isPageSwitchKey(key)) {
                openPageMenu();
            } else if (key != APPKEY_NONE) {
                // Route input to current page
                IPage* current_page = getCurrentPage();
                if (current_page) {
                    current_page->handleInput(key);
                }
            }
            if ((key == APPKEY_UP || key == APPKEY_DOWN) &&
                repeat_key_ != key) {
                repeat_key_ = key;
                gettimeofday(&repeat_since_, nullptr);
                repeat_next_ms_ = 400;  // first repeat after 400 ms
            }
        }

        // Update current page (frozen only while the exit prompt, an overlay
        // or a toast is up; during the first moments of an ESC press the page
        // keeps running so a tap looks like a normal back action).
        IPage* current_page = getCurrentPage();
        if (current_page && !toast_active_ && !exit_prompt_shown_ &&
            !page_menu_open_) {
            current_page->update(delta_time);
        }

        // Resolve a pending volume key once the launcher has had its chance.
        if (volume_key_pending_) {
            struct timeval now;
            gettimeofday(&now, nullptr);
            const bool due =
                now.tv_sec > volume_key_deadline_.tv_sec ||
                (now.tv_sec == volume_key_deadline_.tv_sec &&
                 now.tv_usec >= volume_key_deadline_.tv_usec);
            if (due) {
                volume_key_pending_ = false;
                int percent = systemVolumeRefresh();
                if (percent >= 0 && percent == volume_key_before_) {
                    // The launcher did not react: step the sink ourselves.
                    percent = systemVolumeStep(volume_key_delta_);
                }
                volume_key_delta_ = 0;
                if (percent >= 0) {
                    std::cout << "Volume: " << percent << "% (system)"
                              << std::endl;
                } else {
                    std::cerr << "Volume: system volume unavailable"
                              << std::endl;
                }
                if (current_page) current_page->onVolumeChanged(percent);
            }
        }

        // Hold-to-exit overlay and timing. A tap (< 500 ms) is a plain back
        // action; only after that does the exit prompt appear, and it fills
        // until the two second mark quits the viewer.
        constexpr float kExitHoldSeconds = 2.0f;
        constexpr float kExitPromptDelay = 0.5f;
        if (exit_hold_active_) {
            if (!input_.escHeld()) {
                exit_hold_active_ = false;
                if (exit_prompt_shown_) {
                    exit_prompt_shown_ = false;
                    // Put the frozen page back before resuming updates.
                    if (!exit_snapshot_.empty()) {
                        std::memcpy(fb_.pixels(), exit_snapshot_.data(),
                                    exit_snapshot_.size() * sizeof(uint16_t));
                    }
                }
                // A short tap still reaches the page (cancel frequency input,
                // leave the aircraft detail view, ...).
                if (current_page) {
                    // The page gets the tap first: it may close help, leave a
                    // detail view or cancel an editor. If it did not use it,
                    // ESC opens the page menu.
                    if (!current_page->handleInput(APPKEY_ESC)) {
                        openPageMenu();
                    } else {
                        current_page->update(0.05f);
                    }
                }
            } else {
                struct timeval now;
                gettimeofday(&now, nullptr);
                const float held =
                    (now.tv_sec - exit_hold_start_.tv_sec) +
                    (now.tv_usec - exit_hold_start_.tv_usec) / 1000000.0f;
                if (held >= kExitHoldSeconds) {
                    std::cout << "PageManager: Exit confirmed, stopping..."
                              << std::endl;
                    running_ = false;
                } else if (held >= kExitPromptDelay) {
                    if (!exit_prompt_shown_) {
                        // Freeze the page frame so the translucent prompt
                        // does not flicker between page redraws, and so
                        // repeated blends do not accumulate on the buffer.
                        exit_prompt_shown_ = true;
                        exit_snapshot_.resize(fb_.pixelCount());
                        std::memcpy(exit_snapshot_.data(), fb_.pixels(),
                                    exit_snapshot_.size() * sizeof(uint16_t));
                    }
                    const float progress =
                        (held - kExitPromptDelay) /
                        (kExitHoldSeconds - kExitPromptDelay);
                    std::memcpy(fb_.pixels(), exit_snapshot_.data(),
                                exit_snapshot_.size() * sizeof(uint16_t));
                    drawExitPrompt(progress);
                    fb_.update();
                }
            }
        }

        // Page menu: redraw the frozen frame plus the translucent bar every
        // loop so repeated blends never pile up.
        if (repeat_key_ != APPKEY_NONE) {
            if (!input_.isHeld(repeat_key_)) {
                repeat_key_ = APPKEY_NONE;
            } else {
                struct timeval now;
                gettimeofday(&now, nullptr);
                const int held = static_cast<int>(
                    (now.tv_sec - repeat_since_.tv_sec) * 1000 +
                    (now.tv_usec - repeat_since_.tv_usec) / 1000);
                if (held >= repeat_next_ms_) {
                    if (page_menu_open_) {
                        handlePageMenuInput(repeat_key_);
                    } else if (IPage* page = getCurrentPage()) {
                        page->handleInput(repeat_key_);
                    }
                    // 8/s at first, then 12/s and 16/s the longer it is held.
                    const int step = held > 1500 ? 60 : (held > 800 ? 80 : 120);
                    repeat_next_ms_ = held + step;
                }
            }
        }

        if (page_menu_open_) {
            restoreSnapshot(page_menu_snapshot_);
            updateMenuScroll(delta_time);
            drawPageMenu();
            fb_.update();
        }

        if (screenshot_requested_) {
            screenshot_requested_ = false;
            const std::string path = makeScreenshotPath();
            if (fb_.saveScreenshot(path.c_str())) {
                std::cout << "Screenshot saved: " << path << std::endl;
                toast_snapshot_.assign(fb_.pixels(),
                                       fb_.pixels() + fb_.pixelCount());
                toast_active_ = true;
                gettimeofday(&toast_until_, nullptr);
                toast_until_.tv_usec += 1200000;
                if (toast_until_.tv_usec >= 1000000) {
                    toast_until_.tv_usec -= 1000000;
                    toast_until_.tv_sec += 1;
                }
            } else {
                std::cerr << "Screenshot failed" << std::endl;
            }
        }

        if (toast_active_) {
            struct timeval now;
            gettimeofday(&now, nullptr);
            if (now.tv_sec > toast_until_.tv_sec ||
                (now.tv_sec == toast_until_.tv_sec &&
                 now.tv_usec >= toast_until_.tv_usec)) {
                toast_active_ = false;
                toast_snapshot_.clear();
            } else {
                // Keep the frozen page under the toast; redrawing the toast
                // over the same frame would accumulate its alpha.
                if (toast_snapshot_.size() == fb_.pixelCount()) {
                    std::memcpy(fb_.pixels(), toast_snapshot_.data(),
                                toast_snapshot_.size() * sizeof(uint16_t));
                }
                drawScreenshotToast();
                fb_.update();
            }
        }

        // Frame rate control (~33 FPS)
        usleep(30000);
    }

    std::cout << "PageManager: Main loop stopped" << std::endl;
    // Leave the page now, while the SDR is still open: main() closes the
    // dongle next, and page worker threads must not touch it after that.
    if (!pages_.empty() && current_page_index_ < pages_.size()) {
        pages_[current_page_index_]->onExit();
        page_exited_ = true;
    }
    return 0;
}

void PageManager::stop() {
    std::cout << "PageManager: Stopping main loop" << std::endl;
    running_ = false;
}

bool PageManager::isPageSwitchKey(AppKeyCode key) const {
    return key == APPKEY_TAB;
}

void PageManager::transitionToPage(size_t new_index) {
    if (new_index >= pages_.size()) {
        std::cerr << "PageManager: Invalid page index " << new_index << std::endl;
        return;
    }

    if (new_index == current_page_index_) {
        return;  // Already on this page
    }

    std::cout << "PageManager: Switching from '" << pages_[current_page_index_]->getName()
              << "' to '" << pages_[new_index]->getName() << "'" << std::endl;

    // Exit current page
    pages_[current_page_index_]->onExit();

    // Clear screen for transition
    fb_.clear(COLOR_BG_DARK);
    fb_.update();

    // Switch to new page
    current_page_index_ = new_index;

    // Enter new page
    pages_[current_page_index_]->onEnter();
}

void PageManager::drawText6x8(int x, int y, const char* text,
                              uint16_t color) {
    for (const char* p = text; *p != '\0'; ++p) {
        const int index = static_cast<int>(*p) - 32;
        if (index < 0 || index >= 95) {
            x += FONT_6X8_WIDTH;
            continue;
        }
        for (int row = 0; row < FONT_6X8_HEIGHT; ++row) {
            const uint8_t bits = font6x8[index][row];
            for (int col = 0; col < FONT_6X8_WIDTH; ++col) {
                if (bits & (0x80 >> col)) {
                    fb_.drawPixel(x + col, y + row, color);
                }
            }
        }
        x += FONT_6X8_WIDTH;
    }
}

void PageManager::drawScreenshotToast() {
    const char* text = "SCREENSHOT SAVED";
    const int text_w = static_cast<int>(std::strlen(text)) * FONT_6X8_WIDTH;
    const int w = text_w + 10;
    const int h = FONT_6X8_HEIGHT + 6;
    const int x = (fb_.getWidth() - w) / 2;
    const int y = (fb_.getHeight() - h) / 2;
    // Rounded, translucent, no border, centered on the screen.
    drawRoundedPanel(x, y, w, h, 5, COLOR_DIALOG_BG, 0.78f);
    drawText6x8(x + 5, y + 3, text, COLOR_TEXT_BRIGHT);
}

void PageManager::drawRoundedPanel(int x, int y, int w, int h, int radius,
                                   uint16_t color, float alpha) {
    if (w <= 0 || h <= 0) return;
    radius = std::max(0, std::min(radius, std::min(w / 2, h / 2)));
    for (int row = 0; row < h; ++row) {
        int inset = 0;
        if (row < radius) {
            const float dy = radius - (row + 0.5f);
            inset = radius - static_cast<int>(std::lround(
                                 std::sqrt(radius * radius - dy * dy)));
        } else if (row >= h - radius) {
            const float dy = (row + 0.5f) - (h - radius);
            inset = radius - static_cast<int>(std::lround(
                                 std::sqrt(radius * radius - dy * dy)));
        }
        for (int col = 0; col < w - 2 * inset; ++col) {
            fb_.blendPixel(x + inset + col, y + row, color, alpha);
        }
    }
}

void PageManager::drawExitPrompt(float progress) {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    if (w <= 0 || h <= 0) return;

    progress = progress < 0.0f ? 0.0f : (progress > 1.0f ? 1.0f : progress);

    // Dim the page, then lay a translucent panel on top of it.
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            fb_.blendPixel(x, y, COLOR_BLACK, 0.45f);
        }
    }

    const int panel_w = 224;
    const int panel_h = 46;
    const int px = (w - panel_w) / 2;
    const int py = (h - panel_h) / 2;
    drawRoundedPanel(px, py, panel_w, panel_h, 9, COLOR_DIALOG_BG, 0.82f);

    const char* title = "HOLD ESC 2S TO EXIT";
    const int title_w = static_cast<int>(std::strlen(title)) * FONT_6X8_WIDTH;
    drawText6x8(px + (panel_w - title_w) / 2, py + 10, title,
                COLOR_TEXT_BRIGHT);

    const int bar_x = px + 16;
    const int bar_y = py + 30;
    const int bar_w = panel_w - 32;
    fb_.fillRect(bar_x, bar_y, bar_w, 4, COLOR_GRID);
    const int filled = static_cast<int>(bar_w * progress);
    if (filled > 0) {
        fb_.fillRect(bar_x, bar_y, filled, 4, COLOR_SPECTRUM);
    }
}

void PageManager::drawCircleOutline(int cx, int cy, int radius,
                                    uint16_t color) {
    if (radius <= 0) return;
    int x = radius;
    int y = 0;
    int err = 1 - radius;
    while (x >= y) {
        fb_.drawPixel(cx + x, cy + y, color);
        fb_.drawPixel(cx + y, cy + x, color);
        fb_.drawPixel(cx - y, cy + x, color);
        fb_.drawPixel(cx - x, cy + y, color);
        fb_.drawPixel(cx - x, cy - y, color);
        fb_.drawPixel(cx - y, cy - x, color);
        fb_.drawPixel(cx + y, cy - x, color);
        fb_.drawPixel(cx + x, cy - y, color);
        ++y;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            --x;
            err += 2 * (y - x) + 1;
        }
    }
}

void PageManager::restoreSnapshot(const std::vector<uint16_t>& snapshot) {
    if (snapshot.empty()) return;
    if (snapshot.size() != fb_.pixelCount()) return;
    std::memcpy(fb_.pixels(), snapshot.data(),
                snapshot.size() * sizeof(uint16_t));
}

void PageManager::openPageMenu() {
    if (pages_.empty()) return;

    page_menu_entries_.clear();

    const auto index_of = [&](const char* name) {
        for (int i = 0; i < static_cast<int>(pages_.size()); ++i) {
            if (std::strcmp(pages_[(size_t)i]->getName(), name) == 0) return i;
        }
        return -1;
    };

    const int adsb_index = index_of("ADSB");
    const int ais_index = index_of("AIS");
    const int aprs_index = index_of("APRS");
    const int fax_index = index_of("FAX");
    const int scanner_index = index_of("Scanner");
    const int dab_index = index_of("DAB+");
    const int sat_index = index_of("SAT");
    const int settings_index = index_of("Settings");
    const int esp_index = index_of("2.4 GHz");
    const int drones_index = index_of("Drones");

    // Pages the operator hid in Settings > MENU ITEMS.
    std::vector<std::string> hidden;
    {
        const auto& data = AppConfig::instance().data();
        const auto menu = data.find("menu");
        if (menu != data.end() && menu->is_object()) {
            const auto list = menu->find("hidden");
            if (list != menu->end() && list->is_array()) {
                for (const auto& entry : *list) {
                    if (entry.is_string()) hidden.push_back(entry.get<std::string>());
                }
            }
        }
    }
    const auto is_hidden = [&](int page_index) {
        if (page_index < 0) return true;
        const char* name = pages_[(size_t)page_index]->getName();
        if (std::strcmp(name, "Settings") == 0) return false;  // never hide
        return std::find(hidden.begin(), hidden.end(), name) != hidden.end();
    };

    std::vector<bool> placed(pages_.size(), false);

    // One continuous flow of tiles: hidden pages simply drop out and every
    // following tile moves up into their place, across row boundaries too.
    const auto add = [&](int page_index, bool shortcut) {
        if (page_index < 0 || is_hidden(page_index)) return;
        const int row = static_cast<int>(page_menu_entries_.size()) / 5;
        page_menu_entries_.push_back({page_index, shortcut, row});
        if (!shortcut) placed[(size_t)page_index] = true;
    };

    // Radio pages in registration order, then the tracker/capture pages,
    // Settings, and finally the ESP32 / Remote ID pages.
    for (int i = 0; i < static_cast<int>(pages_.size()); ++i) {
        if (i == ais_index || i == aprs_index || i == fax_index ||
            i == scanner_index || i == dab_index || i == sat_index ||
            i == settings_index || i == esp_index || i == drones_index) {
            continue;
        }
        add(i, false);
    }
    add(ais_index, false);
    add(aprs_index, false);
    add(fax_index, false);
    add(scanner_index, false);
    add(dab_index, false);
    add(sat_index, false);
    add(settings_index, false);
    add(esp_index, false);
    add(drones_index, false);
    for (int i = 0; i < static_cast<int>(pages_.size()); ++i) {
        if (!placed[(size_t)i] && i != dab_index && i != settings_index &&
            i != adsb_index) {
            add(i, false);
        }
    }

    page_menu_selection_ = 0;
    for (size_t i = 0; i < page_menu_entries_.size(); ++i) {
        if (!page_menu_entries_[i].radar_shortcut &&
            page_menu_entries_[i].page_index == (int)current_page_index_) {
            page_menu_selection_ = i;
            break;
        }
    }
    menu_scroll_ = 0;
    ensureMenuRowVisible();
    menu_scroll_anim_ = static_cast<float>(menu_scroll_);

    page_menu_snapshot_.resize(fb_.pixelCount());
    std::memcpy(page_menu_snapshot_.data(), fb_.pixels(),
                page_menu_snapshot_.size() * sizeof(uint16_t));

    // Dim the frozen frame once and keep it: the scrolling tiles are clipped
    // by copying this frame back outside the panel, so it must not be dimmed
    // again on every frame.
    for (int y = 0; y < fb_.getHeight(); ++y) {
        for (int x = 0; x < fb_.getWidth(); ++x) {
            fb_.blendPixel(x, y, COLOR_BLACK, 0.45f);
        }
    }
    page_menu_dimmed_ = page_menu_snapshot_;
    std::memcpy(page_menu_dimmed_.data(), fb_.pixels(),
                page_menu_dimmed_.size() * sizeof(uint16_t));
    std::memcpy(fb_.pixels(), page_menu_snapshot_.data(),
                page_menu_snapshot_.size() * sizeof(uint16_t));

    page_menu_open_ = true;
    std::cout << "PageManager: Page menu open" << std::endl;
}

void PageManager::closePageMenu(bool restore) {
    page_menu_open_ = false;
    if (restore) {
        restoreSnapshot(page_menu_snapshot_);
        fb_.update();
    }
    page_menu_snapshot_.clear();
}

void PageManager::handlePageMenuInput(AppKeyCode key) {
    const size_t count = page_menu_entries_.size();
    if (count == 0) {
        closePageMenu(false);
        return;
    }

    const auto row_entries = [&](int row) {
        std::vector<size_t> indices;
        for (size_t i = 0; i < count; ++i) {
            if (page_menu_entries_[i].row == row) indices.push_back(i);
        }
        return indices;
    };
    const auto position_in_row = [&](size_t selection) {
        const int row = page_menu_entries_[selection].row;
        const auto indices = row_entries(row);
        for (size_t i = 0; i < indices.size(); ++i) {
            if (indices[i] == selection) return i;
        }
        return size_t{0};
    };

    switch (key) {
        case APPKEY_TAB:
            // Tab alone walks through every entry, across both rows.
            page_menu_selection_ = (page_menu_selection_ + 1) % count;
            break;

        case APPKEY_RIGHT: {
            const int row = page_menu_entries_[page_menu_selection_].row;
            const auto indices = row_entries(row);
            size_t pos = position_in_row(page_menu_selection_);
            pos = (pos + 1) % indices.size();
            page_menu_selection_ = indices[pos];
            break;
        }

        case APPKEY_LEFT: {
            const int row = page_menu_entries_[page_menu_selection_].row;
            const auto indices = row_entries(row);
            size_t pos = position_in_row(page_menu_selection_);
            pos = (pos + indices.size() - 1) % indices.size();
            page_menu_selection_ = indices[pos];
            break;
        }

        case APPKEY_DOWN:
        case APPKEY_UP: {
            int rows = 1;
            for (const auto& entry : page_menu_entries_) {
                rows = std::max(rows, entry.row + 1);
            }
            const int row = page_menu_entries_[page_menu_selection_].row;
            const int step = (key == APPKEY_DOWN) ? 1 : -1;
            const int target_row = (row + step + rows) % rows;
            const auto target = row_entries(target_row);
            if (!target.empty()) {
                size_t pos = position_in_row(page_menu_selection_);
                if (pos >= target.size()) pos = target.size() - 1;
                page_menu_selection_ = target[pos];
            }
            break;
        }

        case APPKEY_ENTER: {
            const PageMenuEntry entry = page_menu_entries_[page_menu_selection_];
            if (!entry.radar_shortcut &&
                entry.page_index == (int)current_page_index_) {
                closePageMenu(true);
                break;
            }

            page_menu_open_ = false;
            page_menu_snapshot_.clear();
            if (entry.page_index != (int)current_page_index_) {
                transitionToPage((size_t)entry.page_index);
            }
            if (entry.radar_shortcut) {
                pages_[(size_t)entry.page_index]->onShortcut("radar");
            }
            break;
        }

        case APPKEY_ESC:
            closePageMenu(true);
            break;

        default:
            break;
    }
    ensureMenuRowVisible();
}

void PageManager::drawPageIcon(int page_index, int x, int y,
                               uint16_t color) {
    if (page_index < 0 || page_index >= (int)pages_.size()) return;
    const char* name = pages_[page_index]->getName();

    if (std::strcmp(name, "SDR") == 0) {
        // Mini spectrum with a waterfall underneath.
        static const uint8_t bars[9] = {2, 4, 6, 9, 5, 8, 3, 7, 4};
        const int base = y + 10;
        for (int i = 0; i < 9; ++i) {
            fb_.fillRect(x + 1 + i * 2, base - bars[i], 1, bars[i], color);
        }
        fb_.fillRect(x, y + 13, 18, 1, color);
        fb_.fillRect(x, y + 16, 18, 1, color);
    } else if (std::strcmp(name, "Spectrum") == 0) {
        // Wideband trace with a baseline.
        static const int points[][2] = {
            {0, 11}, {2, 9}, {4, 12}, {6, 7}, {8, 10},
            {10, 4}, {12, 8}, {14, 2}, {17, 6},
        };
        constexpr int count = (int)(sizeof(points) / sizeof(points[0]));
        for (int i = 0; i + 1 < count; ++i) {
            fb_.drawLine(x + points[i][0], y + points[i][1],
                         x + points[i + 1][0], y + points[i + 1][1], color);
        }
        fb_.fillRect(x, y + 14, 18, 1, color);
        fb_.fillRect(x + 14, y + 1, 2, 2, color);
    } else if (std::strcmp(name, "2.4 GHz") == 0) {
        // Chip with pins, antenna on top.
        fb_.drawRect(x + 4, y + 7, 10, 10, color);
        for (int i = 0; i < 3; ++i) {
            fb_.fillRect(x + 1, y + 9 + i * 3, 3, 1, color);
            fb_.fillRect(x + 14, y + 9 + i * 3, 3, 1, color);
        }
        fb_.fillRect(x + 9, y + 2, 1, 5, color);
        fb_.fillRect(x + 6, y + 2, 7, 1, color);
    } else if (std::strcmp(name, "Drones") == 0) {
        // Quadcopter from above.
        fb_.drawLine(x + 4, y + 5, x + 13, y + 14, color);
        fb_.drawLine(x + 13, y + 5, x + 4, y + 14, color);
        fb_.fillRect(x + 7, y + 8, 4, 4, color);
        for (int i = 0; i < 4; ++i) {
            fb_.drawRect(x + 1 + (i % 2) * 11, y + 2 + (i / 2) * 11, 5, 5, color);
        }
    } else if (std::strcmp(name, "RFI") == 0) {
        fb_.drawLine(x, y + 14, x + 17, y + 14, color);
        fb_.drawLine(x, y + 7, x + 17, y + 7, color);
        fb_.drawLine(x + 8, y + 2, x + 8, y + 17, color);
        fb_.drawLine(x + 5, y + 5, x + 8, y + 2, color);
        fb_.drawLine(x + 11, y + 5, x + 8, y + 2, color);
    } else if (std::strcmp(name, "AIS") == 0) {
        // Anchor: ring with a vertical shank and two curved flukes.
        drawCircleOutline(x + 9, y + 10, 7, color);
        fb_.drawLine(x + 9, y + 3, x + 9, y + 16, color);
        fb_.drawLine(x + 5, y + 6, x + 13, y + 6, color);
        fb_.drawLine(x + 5, y + 13, x + 3, y + 9, color);
        fb_.drawLine(x + 13, y + 13, x + 15, y + 9, color);
    } else if (std::strcmp(name, "APRS") == 0) {
        // Map pin: a ring with a point and a centre dot.
        drawCircleOutline(x + 9, y + 7, 4, color);
        fb_.drawLine(x + 5, y + 9, x + 9, y + 16, color);
        fb_.drawLine(x + 13, y + 9, x + 9, y + 16, color);
        fb_.drawPixel(x + 9, y + 7, color);
    } else if (std::strcmp(name, "Scanner") == 0) {
        // Frequency scale with three tags on leaders; the middle one lit.
        fb_.drawLine(x + 3, y + 1, x + 3, y + 17, color);
        static const int rows[3] = {3, 9, 15};
        for (int i = 0; i < 3; ++i) {
            const int cy = y + rows[i];
            fb_.drawLine(x + 4, cy, x + 7, cy, color);
            fb_.drawPixel(x + 8, cy, color);
            fb_.drawLine(x + 9, cy - 1, x + 17, cy - 1, color);
            fb_.drawLine(x + 9, cy + 1, x + 17, cy + 1, color);
            fb_.drawPixel(x + 17, cy, color);
            if (i == 1) fb_.fillRect(x + 9, cy, 8, 1, color);
        }
    } else if (std::strcmp(name, "DAB+") == 0) {
        fb_.drawLine(x + 3, y + 6, x + 13, y + 1, color);
        fb_.drawRect(x + 1, y + 6, 16, 10, color);
        drawCircleOutline(x + 12, y + 11, 2, color);
        fb_.drawLine(x + 4, y + 10, x + 7, y + 10, color);
        fb_.drawLine(x + 4, y + 12, x + 7, y + 12, color);
    } else if (std::strcmp(name, "FAX") == 0) {
        // Sheet of paper with a wavy trace: a chart coming off the fax.
        fb_.drawRect(x + 2, y + 1, 14, 16, color);
        fb_.drawLine(x + 4, y + 4, x + 14, y + 4, color);
        fb_.drawLine(x + 4, y + 6, x + 11, y + 6, color);
        static const int wave[][2] = {
            {4, 13}, {6, 10}, {8, 15}, {10, 10}, {12, 14}, {14, 11},
        };
        constexpr int wave_count = (int)(sizeof(wave) / sizeof(wave[0]));
        for (int i = 0; i + 1 < wave_count; ++i) {
            fb_.drawLine(x + wave[i][0], y + wave[i][1],
                         x + wave[i + 1][0], y + wave[i + 1][1], color);
        }
    } else if (std::strcmp(name, "SAT") == 0) {
        // Satellite: body between two solar panels, antenna on top.
        fb_.drawRect(x + 7, y + 6, 4, 6, color);
        fb_.drawRect(x + 1, y + 7, 4, 4, color);
        fb_.drawRect(x + 13, y + 7, 4, 4, color);
        fb_.drawLine(x + 5, y + 9, x + 7, y + 9, color);
        fb_.drawLine(x + 11, y + 9, x + 13, y + 9, color);
        fb_.drawLine(x + 9, y + 6, x + 9, y + 4, color);
        fb_.drawLine(x + 9, y + 4, x + 12, y + 1, color);
        fb_.drawPixel(x + 13, y + 1, color);
    } else if (std::strcmp(name, "Settings") == 0) {
        // Gear: ring with eight teeth.
        drawCircleOutline(x + 9, y + 9, 5, color);
        for (int i = 0; i < 8; ++i) {
            const float a = i * 3.14159265f / 4.0f;
            fb_.drawLine(x + 9 + static_cast<int>(std::lround(std::cos(a) * 5.0f)),
                         y + 9 + static_cast<int>(std::lround(std::sin(a) * 5.0f)),
                         x + 9 + static_cast<int>(std::lround(std::cos(a) * 8.0f)),
                         y + 9 + static_cast<int>(std::lround(std::sin(a) * 8.0f)),
                         color);
        }
    } else if (std::strcmp(name, "ACARS") == 0) {
        // Radio mast with two side waves.
        fb_.drawLine(x + 9, y + 16, x + 9, y + 7, color);
        fb_.drawLine(x + 4, y + 16, x + 14, y + 16, color);
        fb_.drawLine(x + 9, y + 7, x + 5, y + 11, color);
        fb_.drawLine(x + 9, y + 7, x + 13, y + 11, color);
        fb_.drawLine(x + 2, y + 8, x + 2, y + 12, color);
        fb_.drawLine(x + 16, y + 8, x + 16, y + 12, color);
    } else if (std::strcmp(name, "ADSB") == 0) {
        // Radar ring with a small aircraft.
        drawCircleOutline(x + 9, y + 9, 8, color);
        fb_.fillRect(x + 9, y + 4, 1, 8, color);
        fb_.fillRect(x + 4, y + 7, 11, 1, color);
        fb_.fillRect(x + 6, y + 12, 7, 1, color);
    } else {
        fb_.drawRect(x + 1, y + 1, 16, 16, color);
    }
}

void PageManager::drawRadarIcon(int cx, int cy, uint16_t color) {
    drawCircleOutline(cx, cy, 8, color);
    // Sweep line and a couple of blips.
    fb_.drawLine(cx, cy, cx + 6, cy - 6, color);
    fb_.drawLine(cx, cy, cx + 3, cy - 7, color);
    fb_.drawPixel(cx - 4, cy + 2, color);
    fb_.drawPixel(cx + 2, cy + 4, color);
    fb_.drawPixel(cx, cy, color);
}

void PageManager::ensureMenuFonts() const {
    if (menu_fonts_loaded_) return;
    menu_fonts_loaded_ = true;
    ui::loadRetroText(menu_title_font_, 12);
    ui::loadRetroText(menu_label_font_, 10);
}

void PageManager::drawRetroPageMenu() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    if (w <= 0 || h <= 0 || pages_.empty()) return;
    ensureMenuFonts();

    constexpr uint16_t kPaper = 0xFD80;
    constexpr uint16_t kInk = 0x28C0;
    constexpr uint16_t kDim = 0x7A80;
    constexpr uint16_t kGrid = 0xC420;

    fb_.fillRect(0, 0, w, h, kPaper);
    fb_.drawRect(0, 0, w, h, kGrid);

    constexpr int kTileH = 46;
    constexpr int kGap = 5;
    constexpr int kVisibleRows = 2;
    const int tile_w = 56;
    const int panel_w = 5 * tile_w + 4 * kGap + 18;
    const int panel_h = kVisibleRows * kTileH + (kVisibleRows - 1) * kGap + 12;
    const int px = (w - panel_w) / 2;
    const int py = (h - panel_h) / 2 - 4;

    std::vector<int> column(page_menu_entries_.size(), 0);
    {
        int seen[8] = {0};
        for (size_t i = 0; i < page_menu_entries_.size(); ++i) {
            const int row = std::min(7, std::max(0, page_menu_entries_[i].row));
            column[i] = seen[row]++;
        }
    }
    int row_x0[8] = {0};
    int row_count[8] = {0};
    for (const auto& entry : page_menu_entries_) {
        const int row = std::min(7, std::max(0, entry.row));
        ++row_count[row];
    }
    for (int r = 0; r < 8; ++r) {
        if (row_count[r] == 0) continue;
        const int row_w = row_count[r] * tile_w + (row_count[r] - 1) * kGap;
        row_x0[r] = (w - row_w) / 2;
    }

    const int row_pitch = kTileH + kGap;
    const int viewport_top = py + 6;
    for (size_t i = 0; i < page_menu_entries_.size(); ++i) {
        const PageMenuEntry& entry = page_menu_entries_[i];
        const int row = entry.row;
        if (row < menu_scroll_ - 1 || row > menu_scroll_ + kVisibleRows) continue;
        const int x = row_x0[std::min(7, row)] + column[i] * (tile_w + kGap);
        const float offset =
            (static_cast<float>(row) - menu_scroll_anim_) * row_pitch;
        const int y = viewport_top + static_cast<int>(std::lround(offset));
        if (y + kTileH <= 18 || y >= 152) continue;

        const bool selected = (page_menu_selection_ == i);
        const bool current = !entry.radar_shortcut &&
                             entry.page_index == (int)current_page_index_;

        fb_.fillRect(x, y, tile_w, kTileH, selected ? kInk : kPaper);
        fb_.drawRect(x, y, tile_w, kTileH, selected ? kInk : kGrid);
        // Page icon in the printed line style; inverse on the selected tile.
        const uint16_t icon_color = selected ? kPaper : kInk;
        if (entry.radar_shortcut) {
            drawRadarIcon(x + tile_w / 2, y + 14, icon_color);
        } else {
            drawPageIcon(entry.page_index, x + (tile_w - 18) / 2, y + 5,
                         icon_color);
        }

        char number[8];
        std::snprintf(number, sizeof(number), "%02zu", i + 1);
        if (menu_label_font_.valid()) {
            const int nw = menu_label_font_.textWidth(number);
            menu_label_font_.draw(fb_, x + tile_w - nw - 4, y + 12, number,
                                  selected ? kPaper : kDim);
        }

        const char* label = entry.radar_shortcut
                                ? "RADAR"
                                : pages_[(size_t)entry.page_index]->getName();
        const int lw = menu_label_font_.valid()
                           ? menu_label_font_.textWidth(label)
                           : static_cast<int>(std::strlen(label)) * 6;
        const uint16_t lc = selected ? kPaper : kInk;
        if (menu_label_font_.valid()) {
            menu_label_font_.draw(fb_, x + (tile_w - lw) / 2, y + 36, label, lc);
        } else {
            drawText6x8(x + (tile_w - lw) / 2, y + 29, label, lc);
        }

        if (current) {
            fb_.fillRect(x + tile_w / 2 - 1, y + kTileH - 5, 2, 2,
                         selected ? kPaper : kInk);
        }
    }

    // Header and footer are painted last so scrolling tiles clip against them.
    fb_.fillRect(0, 0, w, 18, kInk);
    if (menu_label_font_.valid()) {
        menu_label_font_.draw(fb_, 8, 31, "SELECT A PAGE", kDim);
    } else {
        drawText6x8(8, 22, "SELECT A PAGE", kDim);
    }
    if (menu_title_font_.valid()) {
        menu_title_font_.draw(fb_, 6, 14, "PAGES", kPaper);
        const char* hint = "TAB / ESC";
        menu_title_font_.draw(fb_, w - 6 - menu_title_font_.textWidth(hint),
                              14, hint, kPaper);
    } else {
        drawText6x8(6, 5, "PAGES", kPaper);
    }
    fb_.fillRect(0, 152, w, h - 152, kPaper);
    fb_.fillRect(0, 152, w, 1, kGrid);
    const char* foot = "ENTER OPEN    ESC CLOSE";
    if (menu_label_font_.valid()) {
        const int fw = menu_label_font_.textWidth(foot);
        menu_label_font_.draw(fb_, (w - fw) / 2, 164, foot, kDim);
    } else {
        drawText6x8((w - static_cast<int>(std::strlen(foot)) * 6) / 2, 158,
                    foot, kDim);
    }
}

void PageManager::drawPageMenu() {
    if (ui::retro()) {
        drawRetroPageMenu();
        return;
    }
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    if (w <= 0 || h <= 0 || pages_.empty()) return;

    // The frozen page, dimmed once when the menu opened. Copying it back each
    // frame is what keeps the sliding tiles clipped to the panel.
    if (page_menu_dimmed_.size() == fb_.pixelCount()) {
        std::memcpy(fb_.pixels(), page_menu_dimmed_.data(),
                    page_menu_dimmed_.size() * sizeof(uint16_t));
    }

    constexpr int kColumns = 5;
    constexpr int kTileH = 46;
    constexpr int kGap = 5;
    constexpr int kVisibleRows = 2;
    const int tile_w = 56;
    const int panel_w = kColumns * tile_w + (kColumns - 1) * kGap + 18;
    const int panel_h = kVisibleRows * kTileH + (kVisibleRows - 1) * kGap + 12;
    const int px = (w - panel_w) / 2;
    const int py = (h - panel_h) / 2 - 4;

    drawRoundedPanel(px, py, panel_w, panel_h, 10, COLOR_DIALOG_BG, 0.86f);

    const auto draw_tile = [&](size_t index, int x, int y) {
        const PageMenuEntry& entry = page_menu_entries_[index];
        const bool selected = (page_menu_selection_ == index);
        const bool current = !entry.radar_shortcut &&
                             entry.page_index == (int)current_page_index_;

        if (selected) {
            drawRoundedPanel(x, y, tile_w, kTileH, 7, COLOR_SELECTED, 0.95f);
            fb_.fillRect(x + 6, y, tile_w - 12, 1, COLOR_SPECTRUM);
        }

        const uint16_t icon_color = selected ? COLOR_SPECTRUM : COLOR_TEXT_DIM;
        if (entry.radar_shortcut) {
            drawRadarIcon(x + tile_w / 2, y + 14, icon_color);
        } else {
            drawPageIcon(entry.page_index, x + (tile_w - 18) / 2, y + 5,
                         icon_color);
        }

        const char* label = entry.radar_shortcut
                                ? "RADAR"
                                : pages_[(size_t)entry.page_index]->getName();
        const int label_w = (int)std::strlen(label) * FONT_6X8_WIDTH;
        drawText6x8(x + (tile_w - label_w) / 2, y + 30, label,
                    selected ? COLOR_WHITE : COLOR_TEXT_DIM);

        if (current) {
            fb_.fillRect(x + tile_w / 2 - 1, y + kTileH - 5, 2, 2,
                         selected ? COLOR_SPECTRUM : COLOR_TEXT_BRIGHT);
        }
    };

    // Column of each entry inside its row.
    std::vector<int> column(page_menu_entries_.size(), 0);
    {
        int seen[8] = {0};
        for (size_t i = 0; i < page_menu_entries_.size(); ++i) {
            const int row = std::min(7, std::max(0, page_menu_entries_[i].row));
            column[i] = seen[row]++;
        }
    }

    // Centre each row independently, like the two-row menu did.
    int row_x0[8] = {0};
    int row_count[8] = {0};
    for (const auto& entry : page_menu_entries_) {
        const int row = std::min(7, std::max(0, entry.row));
        ++row_count[row];
    }
    for (int r = 0; r < 8; ++r) {
        if (row_count[r] == 0) continue;
        const int row_w = row_count[r] * tile_w + (row_count[r] - 1) * kGap;
        row_x0[r] = (w - row_w) / 2;
    }

    const int row_pitch = kTileH + kGap;
    const int viewport_top = py + 6;
    for (size_t i = 0; i < page_menu_entries_.size(); ++i) {
        const int row = page_menu_entries_[i].row;
        if (row < menu_scroll_ - 1 || row > menu_scroll_ + kVisibleRows) continue;
        const int x = row_x0[std::min(7, row)] + column[i] * (tile_w + kGap);
        const float offset =
            (static_cast<float>(row) - menu_scroll_anim_) * row_pitch;
        const int y = viewport_top + static_cast<int>(std::lround(offset));
        if (y + kTileH <= py || y >= py + panel_h) continue;
        draw_tile(i, x, y);
    }

    // Erase whatever slid outside the panel, then draw the key hint under it.
    if (page_menu_dimmed_.size() == fb_.pixelCount()) {
        const auto restore_band = [&](int y0, int y1) {
            y0 = std::max(0, y0);
            y1 = std::min(h, y1);
            if (y1 <= y0) return;
            std::memcpy(fb_.pixels() + (size_t)y0 * w,
                        page_menu_dimmed_.data() + (size_t)y0 * w,
                        (size_t)(y1 - y0) * w * sizeof(uint16_t));
        };
        restore_band(0, py);
        restore_band(py + panel_h, h);
    }

}

void PageManager::updateMenuScroll(float delta_time) {
    const float target = static_cast<float>(menu_scroll_);
    const float speed = 7.0f;  // rows per second
    if (menu_scroll_anim_ < target) {
        menu_scroll_anim_ = std::min(target, menu_scroll_anim_ + delta_time * speed);
    } else if (menu_scroll_anim_ > target) {
        menu_scroll_anim_ = std::max(target, menu_scroll_anim_ - delta_time * speed);
    }
}

void PageManager::ensureMenuRowVisible() {
    if (page_menu_entries_.empty()) return;
    const int row = page_menu_entries_[page_menu_selection_].row;
    int rows = 1;
    for (const auto& entry : page_menu_entries_) rows = std::max(rows, entry.row + 1);
    const int max_scroll = std::max(0, rows - 2);
    if (row < menu_scroll_) menu_scroll_ = row;
    if (row > menu_scroll_ + 1) menu_scroll_ = row - 1;
    menu_scroll_ = std::clamp(menu_scroll_, 0, max_scroll);
}

float PageManager::calculateDeltaTime() {
    struct timeval now;
    gettimeofday(&now, nullptr);

    float delta = (now.tv_sec - last_update_time_.tv_sec) +
                  (now.tv_usec - last_update_time_.tv_usec) / 1000000.0f;

    last_update_time_ = now;
    return delta;
}
