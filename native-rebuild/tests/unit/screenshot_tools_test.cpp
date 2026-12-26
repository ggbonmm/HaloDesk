// Pure-logic tests for the screenshot pin registry, zoom math, OCR language
// choice / text assembly and hotkey settings. No Windows headers: this file
// also builds and runs with a plain Linux g++.
#include "core/screenshot/ocr_model.h"
#include "core/screenshot/pin_model.h"
#include "core/screenshot/screenshot_settings.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
using namespace lume::screenshot;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << what << '\n';
        std::exit(1);
    }
}
bool Near(double a, double b) { return std::abs(a - b) < 1e-9; }

void PinRegistryTests() {
    PinRegistry pins;
    Check(pins.Count() == 0 && pins.TotalPixels() == 0 && !pins.Full(), "registry starts empty");
    Check(!pins.Add(0), "empty pin is rejected");
    const auto first = pins.Add(1000);
    const auto second = pins.Add(2000);
    Check(first && second && *second > *first, "pin ids are issued in order");
    Check(pins.Count() == 2 && pins.TotalPixels() == 3000, "registry tracks count and pixels");
    Check(pins.Contains(*first) && !pins.Contains(*second + 100), "contains reports live pins");
    Check(pins.Remove(*first), "removing a live pin succeeds");
    Check(!pins.Remove(*first), "removing twice fails instead of double-freeing budget");
    Check(pins.TotalPixels() == 2000, "removal releases exactly its pixels");
    const auto third = pins.Add(500);
    Check(third && *third > *second, "ids are never reused after removal");

    PinRegistry capped;
    for (std::size_t i = 0; i < MaxPins; ++i) Check(capped.Add(10).has_value(), "pins up to cap");
    Check(capped.Full() && !capped.Add(10), "pin count cap rejects the next pin");

    PinRegistry budget;
    Check(budget.Add(MaxPinPixels).has_value(), "one pin may use the whole budget");
    Check(!budget.Add(1), "pixel budget rejects overflow");
    PinRegistry oversized;
    Check(!oversized.Add(MaxPinPixels + 1), "a single oversized pin is rejected");
    budget.Clear();
    Check(budget.Count() == 0 && budget.TotalPixels() == 0, "clear resets the registry");
    Check(budget.Add(1).has_value(), "registry is reusable after clear");
}

void PinZoomTests() {
    Check(Near(ClampPinZoom(0), 1) && Near(ClampPinZoom(-2), 1), "invalid zoom falls back to 1");
    Check(Near(ClampPinZoom(0.01), MinPinZoom), "zoom clamps at the minimum");
    Check(Near(ClampPinZoom(99), MaxPinZoom), "zoom clamps at the maximum");
    Check(Near(WheelPinZoom(1, 120), 1.1), "one wheel notch zooms in by 1.1");
    Check(Near(WheelPinZoom(1.1, -120), 1.0), "one notch back returns to 1");
    Check(Near(WheelPinZoom(1, 0), 1), "zero wheel delta keeps zoom");
    Check(WheelPinZoom(1, 30) > 1 && WheelPinZoom(1, 30) < 1.1,
          "fractional wheel delta zooms proportionally");
    Check(Near(WheelPinZoom(MaxPinZoom, 1200), MaxPinZoom), "wheel zoom respects the cap");

    Check(ScaledPinSize(200, 100, 1) == PinSize{200, 100}, "100% keeps the image size");
    Check(ScaledPinSize(200, 100, 0.5) == PinSize{100, 50}, "50% halves both sides");
    Check(ScaledPinSize(200, 100, 2) == PinSize{400, 200}, "200% doubles both sides");
    Check(ScaledPinSize(40, 4000, MinPinZoom) == PinSize{MinPinSide, 400},
          "tiny side stops at the grabbable minimum");
    Check(ScaledPinSize(0, 100, 1) == PinSize{}, "invalid image has no pin size");

    // Cursor at the pin centre stays at the centre after zooming.
    const Rect centred = ZoomedPinRect({100, 100, 300, 200}, 200, 100, 2, {100, 50});
    Check(centred == Rect{0, 50, 400, 250}, "zoom keeps the anchored point under the cursor");
    // Cursor at the top-left corner: the corner does not move.
    const Rect corner = ZoomedPinRect({100, 100, 300, 200}, 200, 100, 0.5, {0, 0});
    Check(corner == Rect{100, 100, 200, 150}, "corner anchor keeps the corner fixed");
    // Anchor outside the window is clamped instead of flinging the pin away.
    const Rect clamped = ZoomedPinRect({100, 100, 300, 200}, 200, 100, 1, {9999, -50});
    Check(clamped.Width() == 200 && clamped.Height() == 100, "out-of-range anchor still sizes");
}

void OcrLanguageTests() {
    const auto none = ChooseOcrLanguage({});
    Check(!none.found && !none.chineseAvailable && none.tag.empty(),
          "no recognizer installed is reported, not crashed on");
    const auto englishOnly = ChooseOcrLanguage({L"en-US"});
    Check(englishOnly.found && englishOnly.tag == L"en-US" && !englishOnly.chineseAvailable,
          "missing Chinese pack falls back but is flagged");
    const auto simplified = ChooseOcrLanguage({L"en-US", L"zh-Hant-TW", L"zh-Hans-CN"});
    Check(simplified.tag == L"zh-Hans-CN" && simplified.chineseAvailable,
          "Simplified Chinese wins over Traditional and English");
    const auto traditional = ChooseOcrLanguage({L"en-US", L"zh-Hant-TW"});
    Check(traditional.tag == L"zh-Hant-TW" && traditional.chineseAvailable,
          "Traditional Chinese wins over English");
    const auto bare = ChooseOcrLanguage({L"ja-JP", L"ZH"});
    Check(bare.tag == L"ZH" && bare.chineseAvailable, "bare zh tag matches case-insensitively");
    const auto notChinese = ChooseOcrLanguage({L"zho-CN", L"en-GB"});
    Check(notChinese.tag == L"en-GB" && !notChinese.chineseAvailable,
          "zho is not mistaken for the zh recognizer");
    const auto other = ChooseOcrLanguage({L"fr-FR", L"de-DE"});
    Check(other.found && other.tag == L"fr-FR" && !other.chineseAvailable,
          "any installed recognizer is better than none");
}

void OcrSizeTests() {
    Check(OcrPrepareScale(0, 100, 10000) == 0, "empty image cannot be prepared");
    Check(OcrPrepareScale(100, 100, 0) == 0, "unknown engine limit cannot be prepared");
    Check(Near(OcrPrepareScale(2000, 1000, 10000), 1), "normal capture is untouched");
    Check(Near(OcrPrepareScale(20000, 5000, 10000), 0.5), "oversized capture downscales");
    Check(OcrPreparedSize(20000, 5000, 10000) == OcrSize{10000, 2500},
          "downscale preserves aspect");
    Check(OcrPreparedSize(200, 100, 10000) == OcrSize{600, 300},
          "small capture upscales at most 3x");
    Check(OcrPreparedSize(512, 256, 10000) == OcrSize{1024, 512},
          "small capture upscales toward the preferred size");
    Check(OcrPreparedSize(200, 100, 400) == OcrSize{400, 200},
          "upscale never crosses the engine limit");
}

void OcrTextTests() {
    Check(JoinOcrLines({}).empty(), "no lines means empty text");
    Check(JoinOcrLines({L"  ", L"\t\r\n"}).empty(), "blank lines only means empty text");
    Check(JoinOcrLines({L"第一行", L"第二行"}) == L"第一行\n第二行", "lines join with newline");
    Check(JoinOcrLines({L"  你好 世界  ", L"", L"\t第二行\r"}) == L"你好 世界\n第二行",
          "lines are trimmed and blanks dropped, inner spacing kept");
}

void SettingsTests() {
    const ScreenshotToolSettings defaults;
    Check(defaults.enabled && defaults.ocrEnabled, "tools are on by default");
    Check(ValidScreenshotSettings(defaults), "default hotkeys are valid");
    Check(!ValidScreenshotHotkey(0, 'A'), "bare key is not a global hotkey");
    Check(!ValidScreenshotHotkey(HotkeyShift, 'A'), "Shift+letter would swallow typing");
    Check(ValidScreenshotHotkey(HotkeyAlt, 'A'), "Alt+letter is a valid hotkey");
    Check(ValidScreenshotHotkey(HotkeyCtrl | HotkeyShift, 0x70), "Ctrl+Shift+F1 is valid");
    Check(!ValidScreenshotHotkey(HotkeyCtrl, 0x1B), "Escape is not a valid hotkey key");
    Check(!ValidScreenshotHotkey(HotkeyCtrl | 0x40, 'A'), "unknown modifier bits are rejected");
    ScreenshotToolSettings colliding = defaults;
    colliding.ocrVk = colliding.captureVk;
    Check(!ValidScreenshotSettings(colliding), "capture and OCR hotkeys must differ");
    ScreenshotToolSettings broken = defaults;
    broken.hotkeyModifiers = 0;
    broken.enabled = false;
    const auto sanitized = SanitizeScreenshotSettings(broken);
    Check(ValidScreenshotSettings(sanitized) && !sanitized.enabled,
          "sanitize repairs hotkeys but keeps the user's on/off choice");
}

int main() {
    PinRegistryTests();
    PinZoomTests();
    OcrLanguageTests();
    OcrSizeTests();
    OcrTextTests();
    SettingsTests();
    std::cout << "screenshot tools tests passed\n";
    return 0;
}
