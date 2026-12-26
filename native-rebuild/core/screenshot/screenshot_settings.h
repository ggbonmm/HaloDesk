#pragma once
#include <cstdint>

namespace lume::screenshot {
// Settings for the screenshot tools (region capture, pin, OCR). Modifier
// bits use the same platform-neutral encoding as the Dock shortcuts:
// 1 Alt, 2 Ctrl, 4 Shift, 8 Win. Keys are Windows virtual-key codes, which
// for letters and digits equal their ASCII codes.
inline constexpr std::uint32_t HotkeyAlt = 1;
inline constexpr std::uint32_t HotkeyCtrl = 2;
inline constexpr std::uint32_t HotkeyShift = 4;
inline constexpr std::uint32_t HotkeyWin = 8;

struct ScreenshotToolSettings {
    bool enabled = true;
    bool ocrEnabled = true;
    std::uint32_t hotkeyModifiers = HotkeyCtrl | HotkeyShift;
    std::uint32_t captureVk = 'A';  // Ctrl+Shift+A: region screenshot
    std::uint32_t ocrVk = 'O';      // Ctrl+Shift+O: screenshot, then OCR
    bool operator==(const ScreenshotToolSettings& other) const {
        return enabled == other.enabled && ocrEnabled == other.ocrEnabled &&
               hotkeyModifiers == other.hotkeyModifiers && captureVk == other.captureVk &&
               ocrVk == other.ocrVk;
    }
};

// A global hotkey must not be a bare key or Shift+letter (that would swallow
// typing everywhere), and the two actions must not collide with each other.
inline bool ValidScreenshotHotkey(std::uint32_t modifiers, std::uint32_t vk) {
    if (modifiers & ~(HotkeyAlt | HotkeyCtrl | HotkeyShift | HotkeyWin)) return false;
    if (!(modifiers & (HotkeyAlt | HotkeyCtrl | HotkeyWin))) return false;
    const bool letterOrDigit = (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z');
    const bool functionKey = vk >= 0x70 && vk <= 0x7B;  // F1..F12
    return letterOrDigit || functionKey;
}

inline bool ValidScreenshotSettings(const ScreenshotToolSettings& settings) {
    return ValidScreenshotHotkey(settings.hotkeyModifiers, settings.captureVk) &&
           ValidScreenshotHotkey(settings.hotkeyModifiers, settings.ocrVk) &&
           settings.captureVk != settings.ocrVk;
}

// Falls back to the defaults for anything invalid, so a hand-edited or
// corrupted preferences file can never leave the tools unusable or register
// a typing-swallowing global hotkey.
inline ScreenshotToolSettings SanitizeScreenshotSettings(ScreenshotToolSettings settings) {
    if (!ValidScreenshotSettings(settings)) {
        const ScreenshotToolSettings defaults;
        settings.hotkeyModifiers = defaults.hotkeyModifiers;
        settings.captureVk = defaults.captureVk;
        settings.ocrVk = defaults.ocrVk;
    }
    return settings;
}
}
