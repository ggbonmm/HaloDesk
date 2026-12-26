#pragma once
#include "core/window_snap/window_snap_model.h"
#include "platform/windows/window_snap/window_snap_engine.h"
#include <windows.h>
#include <string>

namespace lume::shell {
// Owns window snap (窗口分屏吸附): drag-to-edge half/quarter/maximize with
// preview when system Snap is off, and Win+Alt+arrow hotkeys always (see
// core/window_snap/window_snap_model.h for the yield-to-system policy).
// Settings persist in a small JSON file; an empty path keeps them in memory
// only. Defaults on, which is safe because drag-snap auto-suppresses while
// Windows' own arranging is on. A future settings-page toggle only has to
// call SetSettings/SetEnabled here; until then the JSON file is the switch.
// Verification runs never install the hook or hotkeys.
class WindowSnapSession final {
public:
    WindowSnapSession(HINSTANCE instance, std::string preferencesPath, bool verification);
    ~WindowSnapSession();
    WindowSnapSession(const WindowSnapSession&) = delete;
    WindowSnapSession& operator=(const WindowSnapSession&) = delete;

    void Restore();
    bool Shutdown();
    // True while enabled, so a tray-only start stays alive for the hotkeys.
    bool HasWork() const { return settings_.enabled && !verification_; }
    bool Enabled() const { return settings_.enabled; }
    const window_snap::Settings& Settings() const { return settings_; }
    int HotkeysRegistered() const { return engine_.HotkeysRegistered(); }
    bool SystemSnapOn() const { return engine_.SystemSnapOn(); }

    // Persists and applies live (hook/hotkeys/preview follow immediately).
    void SetSettings(window_snap::Settings settings);
    void SetEnabled(bool enabled);

private:
    void Load();
    bool Save() const;

    std::string preferencesPath_;
    bool verification_ = false;
    window_snap::Settings settings_;
    platform::windows::WindowSnapEngine engine_;
};
}  // namespace lume::shell
