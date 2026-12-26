#include "apps/shell/screenshot_session.h"
#include "vendor/nlohmann/json.hpp"
#include <filesystem>
#include <fstream>
#include <utility>

namespace lume::shell {
namespace {
using Json = nlohmann::json;
constexpr int CaptureHotkeyId = 0x5C01;
constexpr int OcrHotkeyId = 0x5C02;
constexpr wchar_t HelperClass[] = L"LumeScreenshotHotkeys";
constexpr std::size_t MaxPreferencesBytes = 4096;

UINT Win32Modifiers(std::uint32_t modifiers) {
    UINT result = MOD_NOREPEAT;
    if (modifiers & screenshot::HotkeyAlt) result |= MOD_ALT;
    if (modifiers & screenshot::HotkeyCtrl) result |= MOD_CONTROL;
    if (modifiers & screenshot::HotkeyShift) result |= MOD_SHIFT;
    if (modifiers & screenshot::HotkeyWin) result |= MOD_WIN;
    return result;
}
}

ScreenshotSession::ScreenshotSession(HINSTANCE instance, std::string preferencesPath,
                                     bool verification)
    : instance_(instance), preferencesPath_(std::move(preferencesPath)),
      verification_(verification) {
    Load();
    enabled_ = settings_.enabled;
    platform::windows::capture::EditorPorts ports;
    ports.ocrEnabled = settings_.ocrEnabled;
    editor_ = std::make_unique<platform::windows::capture::ScreenshotEditor>(instance_,
                                                                             ports);
}

ScreenshotSession::~ScreenshotSession() { Shutdown(); }

void ScreenshotSession::Load() {
    if (preferencesPath_.empty()) return;
    std::ifstream input(std::filesystem::u8path(preferencesPath_), std::ios::binary);
    if (!input) return;
    const std::string data((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    if (data.size() > MaxPreferencesBytes) return;
    const auto value = Json::parse(data, nullptr, false);
    if (!value.is_object() || value.value("version", 0) != 1) return;
    screenshot::ScreenshotToolSettings next;
    next.enabled = value.value("enabled", next.enabled);
    next.ocrEnabled = value.value("ocrEnabled", next.ocrEnabled);
    next.hotkeyModifiers = value.value("hotkeyModifiers", next.hotkeyModifiers);
    next.captureVk = value.value("captureVk", next.captureVk);
    next.ocrVk = value.value("ocrVk", next.ocrVk);
    settings_ = screenshot::SanitizeScreenshotSettings(next);
}

bool ScreenshotSession::Save() const {
    if (preferencesPath_.empty()) return false;
    const Json value{{"version", 1},
                     {"enabled", settings_.enabled},
                     {"ocrEnabled", settings_.ocrEnabled},
                     {"hotkeyModifiers", settings_.hotkeyModifiers},
                     {"captureVk", settings_.captureVk},
                     {"ocrVk", settings_.ocrVk}};
    const auto path = std::filesystem::u8path(preferencesPath_);
    const auto temporary = path.wstring() + L".tmp";
    {
        std::ofstream output(std::filesystem::path(temporary),
                             std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output << value.dump();
        output.flush();
        if (!output) return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return false;
    }
    return true;
}

void ScreenshotSession::Restore() {
    if (verification_ || helper_) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance_;
    wc.lpszClassName = HelperClass;
    wc.lpfnWndProc = HelperProc;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    helper_ = CreateWindowExW(0, HelperClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                              instance_, this);
    if (helper_ && enabled_) RegisterHotkeys();
}

bool ScreenshotSession::Shutdown() {
    UnregisterHotkeys();
    editor_->Stop();
    editor_->ClosePins();
    if (helper_) {
        DestroyWindow(helper_);
        helper_ = nullptr;
    }
    return true;
}

void ScreenshotSession::RegisterHotkeys() {
    if (!helper_ || verification_) return;
    UnregisterHotkeys();
    const UINT modifiers = Win32Modifiers(settings_.hotkeyModifiers);
    // A failed registration (another app owns the combination) must not take
    // the tools down: the tray entries keep working and HotkeysRegistered()
    // reports the conflict.
    captureHotkey_ = RegisterHotKey(helper_, CaptureHotkeyId, modifiers,
                                    settings_.captureVk) != FALSE;
    ocrHotkey_ = settings_.ocrEnabled &&
                 RegisterHotKey(helper_, OcrHotkeyId, modifiers, settings_.ocrVk) != FALSE;
}

void ScreenshotSession::UnregisterHotkeys() {
    if (helper_) {
        if (captureHotkey_) UnregisterHotKey(helper_, CaptureHotkeyId);
        if (ocrHotkey_) UnregisterHotKey(helper_, OcrHotkeyId);
    }
    captureHotkey_ = ocrHotkey_ = false;
}

void ScreenshotSession::StartCapture(bool ocr) {
    if (verification_ || !enabled_) return;
    editor_->Start(ocr && settings_.ocrEnabled);
}

void ScreenshotSession::SetEnabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    settings_.enabled = enabled;
    Save();
    if (!helper_) return;
    if (enabled_)
        RegisterHotkeys();
    else {
        UnregisterHotkeys();
        editor_->Stop();
    }
}

LRESULT CALLBACK ScreenshotSession::HelperProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<ScreenshotSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<ScreenshotSession*>(
            reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self && message == WM_HOTKEY) {
        if (static_cast<int>(w) == CaptureHotkeyId) self->StartCapture(false);
        else if (static_cast<int>(w) == OcrHotkeyId) self->StartCapture(true);
        return 0;
    }
    if (message == WM_NCDESTROY) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, message, w, l);
}
}
