#ifndef IPAGE_H
#define IPAGE_H

#include "input_handler.h"

/**
 * IPage - Abstract interface for all application pages
 *
 * Each page (SDR, ADSB, Menu, etc.) implements this interface to provide
 * a consistent lifecycle and interaction model.
 */
class IPage {
public:
    virtual ~IPage() = default;

    /**
     * Initialize the page (called once at startup)
     * @return true if initialization suc false otherwise
     */
    virtual bool init() = 0;

    /**
     * Clean up page resources (called once at shutdown)
     */
    virtual void cleanup() = 0;

    /**
     * Called when this page becomes the active page
     * Use this to configure hardware, reset state, etc.
     */
    virtual void onEnter() = 0;

    /**
     * Called when this page is about to become inactive
     * Use this to save state, release hardware, etc.
     */
    virtual void onExit() = 0;

    /**
     * Main update loop (called every frame while page is active)
     * @param delta_time Time elapsed since lasin seconds)
     */
    virtual void update(float delta_time) = 0;

    /**
     * Handle input event
     * @param key The key code that was pressed
     * @return true if the key was handled, false otherwise
     */
    virtual bool handleInput(AppKeyCode key) = 0;

    /**
     * Called after the system volume changed (fn+D / fn+S). Pages can use it
     * for transient feedback. The default implementation ignores it.
     * @param percent New sink volume (0-100), or -1 when unavailable
     */
    virtual void onVolumeChanged(int percent) { (void)percent; }

    /**
     * Optional shortcut requested from the page menu (e.g. "radar").
     * Pages that do not support shortcuts keep the default no-op.
     */
    virtual void onShortcut(const char* id) { (void)id; }

    /**
     * Page to switch to after a short ESC tap, or nullptr to stay.
     * PageManager calls this right after forwarding the tap to the page, so
     * a page with no sub-views can use ESC as "go back to the main page".
     */
    virtual const char* backTarget() { return nullptr; }

    /**
     * Get the page name (for display and identification)
     * @return Page name string
     */
    virtual const char* getName() const = 0;

    /**
     * Get a brief description of the page
     * @return Description string
     */
    virtual const char* getDescription() const = 0;
};

#endif // IPAGE_H
