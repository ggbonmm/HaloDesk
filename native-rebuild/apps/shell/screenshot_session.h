#pragma once
#include "core/screenshot/screenshot_settings.h"
#include "platform/windows/screenshot/screenshot_editor.h"
#include <windows.h>
#include <memory>
#include <string>

namespace lume::shell {
// Owns the screenshot tools: region capture editor, pinned screenshots and
// OCR, behind two global hotkeys (default Ctrl+Shift+A capture,
// Ctrl+Shift+O capture-then-OCR) and the tray menu. Settings persist in a
// small JSON file; an empty path keeps them in memory only. Verification
// runs never register hotkeys or count as background work.
class ScreenshotSession final {
public:
    ScreenshotSession(HINSTANCE instance, std::string preferencesPath, bool verification);
    ~ScreenshotSession();
    ScreenshotSession(const ScreenshotSession&) = delete;
    ScreenshotSession& operator=(const ScreenshotSession&) = delete;

    void Restore();
    bool Shutdown();
    // True while the tools are enabled, so a tray-only start stays alive to
    // answer the hotkeys.
    bool HasWork() const { return enabled_ && !verification_; }
    bool Enabled() const { return enabled_; }
    bool OcrEnabled() const { return settings_.ocrEnabled; }
    bool HotkeysRegistered() const { return captureHotkey_ && ocrHotkey_; }
    const screenshot::ScreenshotToolSettings& Settings() const { return settings_; }

    void StartCapture(bool ocr);
    // Persists the switch and registers/unregisters the hotkeys live.
    void SetEnabled(bool enabled);

private:
    void Load();
    bool Save() const;
    void RegisterHotkeys();
    void UnregisterHotkeys();
    static LRESULT CALLBACK HelperProc(HWND, UINT, WPARAM, LPARAM);

    HINSTANCE instance_;
    std::string preferencesPath_;
    bool verification_ = false;
    screenshot::ScreenshotToolSettings settings_;
    bool enabled_ = true;
    HWND helper_ = nullptr;
    bool captureHotkey_ = false, ocrHotkey_ = false;
    std::unique_ptr<platform::windows::capture::ScreenshotEditor> editor_;
};
}
