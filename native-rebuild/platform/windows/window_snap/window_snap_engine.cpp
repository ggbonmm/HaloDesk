#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "platform/windows/window_snap/window_snap_engine.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lume::platform::windows {
namespace {

using window_snap::MonitorArea;
using window_snap::Point;
using window_snap::Rect;
using window_snap::Zone;

constexpr wchar_t HelperClass[] = L"LumeWindowSnapHelper";
constexpr wchar_t PreviewClass[] = L"LumeWindowSnapPreview";
constexpr UINT_PTR DragTimerId = 1;
constexpr UINT DragTickMs = 30;
// A shared (interior) edge must hold the cursor this long before arming, so
// carrying a window across displays does not flash or trigger a snap.
constexpr ULONGLONG SharedEdgeDwellMs = 180;
constexpr int AlreadySnappedTolerancePx = 2;

constexpr std::array<unsigned, 8> HotkeyKeys = {
    window_snap::kVkLeft, window_snap::kVkRight, window_snap::kVkUp,   window_snap::kVkDown,
    window_snap::kVkHome, window_snap::kVkPrior, window_snap::kVkEnd,  window_snap::kVkNext};
constexpr int HotkeyIdBase = 0x5D01;

// The one live engine, for the WinEvent callback (out-of-context callbacks
// carry no user pointer). Set while the hook is installed.
WindowSnapEngine* g_engine = nullptr;

Rect ToRect(const RECT& rect) {
    return Rect{static_cast<int>(rect.left), static_cast<int>(rect.top),
                static_cast<int>(rect.right), static_cast<int>(rect.bottom)};
}
RECT ToRect(const Rect& rect) { return RECT{rect.left, rect.top, rect.right, rect.bottom}; }

struct MonitorList {
    std::vector<MonitorArea> areas;
    std::vector<HMONITOR> handles;
};

BOOL CALLBACK CollectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto* list = reinterpret_cast<MonitorList*>(data);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        list->areas.push_back(MonitorArea{ToRect(info.rcMonitor), ToRect(info.rcWork)});
        list->handles.push_back(monitor);
    }
    return TRUE;
}

// Fresh every sample: display/taskbar changes mid-drag then just work, and
// rcWork is what keeps snapped windows clear of the taskbar on whichever
// edge it sits.
MonitorList EnumerateMonitors() {
    MonitorList list;
    EnumDisplayMonitors(nullptr, nullptr, CollectMonitor, reinterpret_cast<LPARAM>(&list));
    return list;
}

unsigned MonitorDpi(HMONITOR monitor) {
    UINT dpiX = 96, dpiY = 96;
    if (monitor && SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) &&
        dpiX != 0) {
        return dpiX;
    }
    return 96;
}

bool IsShellWindowClass(HWND hwnd) {
    wchar_t name[64] = {};
    if (!GetClassNameW(hwnd, name, static_cast<int>(std::size(name)))) return false;
    static constexpr const wchar_t* kShellClasses[] = {
        L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow", L"Windows.UI.Core.CoreWindow"};
    for (const wchar_t* shellClass : kShellClasses) {
        if (std::wcscmp(name, shellClass) == 0) return true;
    }
    return false;
}

// Windows we may move: visible, top-level, resizable application windows.
// Tool windows (our Dock/island, palettes), the desktop/taskbar, cloaked
// UWP ghosts and captionless fullscreen (games) are left alone.
bool Eligible(HWND hwnd, bool allowOwnProcess) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    if (!allowOwnProcess) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == GetCurrentProcessId()) return false;
    }
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (style & WS_CHILD) return false;
    if (!(style & WS_THICKFRAME)) return false;  // fixed-size: system Snap skips it too
    if (exStyle & WS_EX_TOOLWINDOW) return false;
    if (IsShellWindowClass(hwnd)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked != 0) {
        return false;
    }
    if (!(style & WS_CAPTION)) {
        // Captionless window covering its whole monitor: fullscreen app/game.
        RECT rect{};
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (GetWindowRect(hwnd, &rect) && monitor && GetMonitorInfoW(monitor, &info) &&
            EqualRect(&rect, &info.rcMonitor)) {
            return false;
        }
    }
    return true;
}

// Invisible resize borders: how far GetWindowRect extends past the visible
// DWM frame on each side (typically ~7px left/right/bottom, 0 top).
window_snap::FrameInsets FrameInsetsFor(HWND hwnd) {
    RECT window{};
    RECT frame{};
    if (!GetWindowRect(hwnd, &window) ||
        FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) {
        return {};
    }
    window_snap::FrameInsets insets;
    insets.left = static_cast<int>(frame.left - window.left);
    insets.top = static_cast<int>(frame.top - window.top);
    insets.right = static_cast<int>(window.right - frame.right);
    insets.bottom = static_cast<int>(window.bottom - frame.bottom);
    return insets;
}

bool SystemArrangingOn() {
    BOOL arranging = TRUE;
    if (SystemParametersInfoW(SPI_GETWINARRANGING, 0, &arranging, 0)) {
        return arranging != FALSE;
    }
    DWORD value = 1;
    DWORD bytes = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop",
                     L"WindowArrangementActive", RRF_RT_REG_DWORD, nullptr, &value,
                     &bytes) == ERROR_SUCCESS) {
        return value != 0;
    }
    return true;  // Unknown: yield to the system, the safe side.
}

}  // namespace

struct WindowSnapEngine::DragState {
    HWND hwnd = nullptr;
    int startWidth = 0;
    int startHeight = 0;
    bool wasZoomed = false;   // first size change is the un-maximize, not a resize
    bool cancelled = false;   // Esc pressed, or the drag turned into a resize
    // Shared-edge dwell candidate.
    Zone candidateZone = Zone::None;
    Rect candidateMonitor{};
    ULONGLONG candidateSince = 0;
    // Armed zone: preview is showing and release will snap.
    bool armed = false;
    Zone armedZone = Zone::None;
    MonitorArea armedMonitor{};
};

struct WindowSnapEngine::SavedRects {
    std::unordered_map<HWND, SavedRect> byWindow;
};

WindowSnapEngine::WindowSnapEngine(HINSTANCE instance)
    : instance_(instance), saved_(new SavedRects) {}

WindowSnapEngine::~WindowSnapEngine() {
    Stop();
    delete saved_;
}

void WindowSnapEngine::SetSettings(window_snap::Settings settings) {
    settings_ = window_snap::SanitizeSettings(settings);
    if (!helper_) return;
    if (!settings_.enabled) {
        EndDrag(false);
        RemoveHook();
        UnregisterHotkeys();
        HidePreview();
        return;
    }
    if (settings_.dragSnap)
        InstallHook();
    else {
        EndDrag(false);
        RemoveHook();
        HidePreview();
    }
    if (settings_.hotkeys)
        RegisterHotkeys();
    else
        UnregisterHotkeys();
}

bool WindowSnapEngine::Start() {
    if (helper_) return true;
    RefreshSystemSnap();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance_;
    wc.lpszClassName = HelperClass;
    wc.lpfnWndProc = HelperProc;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    wc.lpszClassName = PreviewClass;
    wc.lpfnWndProc = PreviewProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    helper_ = CreateWindowExW(0, HelperClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                              instance_, this);
    if (!helper_) return false;
    preview_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                                   WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                               PreviewClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                               instance_, this);
    if (preview_) SetLayeredWindowAttributes(preview_, 0, 110, LWA_ALPHA);
    if (settings_.enabled) {
        if (settings_.dragSnap) InstallHook();
        if (settings_.hotkeys) RegisterHotkeys();
    }
    return true;
}

void WindowSnapEngine::Stop() {
    EndDrag(false);
    RemoveHook();
    UnregisterHotkeys();
    if (preview_) {
        DestroyWindow(preview_);
        preview_ = nullptr;
    }
    if (helper_) {
        DestroyWindow(helper_);
        helper_ = nullptr;
    }
}

void WindowSnapEngine::RefreshSystemSnap() { systemSnapOn_ = SystemArrangingOn(); }

void WindowSnapEngine::InstallHook() {
    if (hook_ || !helper_) return;
    g_engine = this;
    hook_ = SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr,
                            WinEventProc, 0, 0,
                            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!hook_ && g_engine == this) g_engine = nullptr;
}

void WindowSnapEngine::RemoveHook() {
    if (hook_) {
        UnhookWinEvent(hook_);
        hook_ = nullptr;
    }
    if (g_engine == this) g_engine = nullptr;
}

void WindowSnapEngine::RegisterHotkeys() {
    if (!helper_) return;
    // Win+Alt+arrows: the system owns Win+arrows, this combination is free
    // on a stock install. A conflict loses only that one key; calling again
    // retries the keys that failed (e.g. after the other app exits).
    for (std::size_t i = 0; i < HotkeyKeys.size(); ++i) {
        if (hotkeyRegistered_[i]) continue;
        if (RegisterHotKey(helper_, HotkeyIdBase + static_cast<int>(i),
                           MOD_WIN | MOD_ALT | MOD_NOREPEAT, HotkeyKeys[i])) {
            hotkeyRegistered_[i] = true;
            ++hotkeysRegistered_;
        }
    }
}

void WindowSnapEngine::UnregisterHotkeys() {
    if (helper_) {
        for (std::size_t i = 0; i < HotkeyKeys.size(); ++i) {
            if (hotkeyRegistered_[i]) {
                UnregisterHotKey(helper_, HotkeyIdBase + static_cast<int>(i));
            }
            hotkeyRegistered_[i] = false;
        }
    }
    hotkeysRegistered_ = 0;
}

void CALLBACK WindowSnapEngine::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                             LONG idObject, LONG, DWORD, DWORD) {
    if (!g_engine || !hwnd || idObject != OBJID_WINDOW) return;
    if (event == EVENT_SYSTEM_MOVESIZESTART)
        g_engine->OnMoveSizeStart(hwnd);
    else if (event == EVENT_SYSTEM_MOVESIZEEND)
        g_engine->OnMoveSizeEnd(hwnd);
}

void WindowSnapEngine::OnMoveSizeStart(HWND hwnd) {
    if (!settings_.enabled || !settings_.dragSnap || drag_) return;
    RefreshSystemSnap();
    // System Snap covers every drag zone; do not even poll while it is on
    // (unless forced), so there is no preview to fight with.
    if (systemSnapOn_ && !settings_.dragSnapEvenIfSystemSnap) return;
    // Keyboard move (Alt+Space, M) has no button down and the cursor is
    // parked wherever it was; only mouse drags snap.
    if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return;
    if (!Eligible(hwnd, false)) return;
    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) return;
    drag_ = new DragState;
    drag_->hwnd = hwnd;
    drag_->startWidth = static_cast<int>(rect.right - rect.left);
    drag_->startHeight = static_cast<int>(rect.bottom - rect.top);
    drag_->wasZoomed = IsZoomed(hwnd) != FALSE;
    SetTimer(helper_, DragTimerId, DragTickMs, nullptr);
}

void WindowSnapEngine::OnMoveSizeEnd(HWND hwnd) {
    if (drag_ && drag_->hwnd == hwnd) EndDrag(true);
}

namespace {
struct Sample {
    Zone zone = Zone::None;
    MonitorArea monitor{};
    bool sharedEdge = false;
    Rect preview{};
};

// One cursor sample -> the zone it would snap to, policy applied.
std::optional<Sample> SampleCursor(const window_snap::Settings& settings, bool systemSnapOn) {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return std::nullopt;
    const MonitorList monitors = EnumerateMonitors();
    const auto index = window_snap::MonitorForPoint(Point{static_cast<int>(cursor.x), static_cast<int>(cursor.y)}, monitors.areas);
    if (!index) return std::nullopt;
    const unsigned dpi = MonitorDpi(monitors.handles[*index]);
    const Zone detected = window_snap::ZoneForCursor(
        Point{static_cast<int>(cursor.x), static_cast<int>(cursor.y)}, monitors.areas[*index],
        window_snap::ScaleDip(settings.edgeThresholdDip, dpi),
        window_snap::ScaleDip(settings.cornerExtentDip, dpi));
    const Zone zone = window_snap::DecideDragZone(detected, settings, systemSnapOn);
    if (zone == Zone::None) return std::nullopt;
    Sample sample;
    sample.zone = zone;
    sample.monitor = monitors.areas[*index];
    sample.sharedEdge = window_snap::ZoneEdgeIsShared(zone, *index, monitors.areas);
    sample.preview = window_snap::SnapRect(zone, sample.monitor.work, settings.gapPx);
    if (sample.preview.Empty()) return std::nullopt;
    return sample;
}
}  // namespace

void WindowSnapEngine::OnDragTick() {
    if (!drag_) return;
    if (!IsWindow(drag_->hwnd) || (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
        drag_->cancelled = true;
        drag_->armed = false;
        HidePreview();
        return;
    }
    RECT rect{};
    if (GetWindowRect(drag_->hwnd, &rect)) {
        const int width = static_cast<int>(rect.right - rect.left);
        const int height = static_cast<int>(rect.bottom - rect.top);
        if (std::abs(width - drag_->startWidth) > 2 ||
            std::abs(height - drag_->startHeight) > 2) {
            if (drag_->wasZoomed) {
                // Dragging a maximized window restores its normal size
                // mid-drag; adopt it and keep tracking.
                drag_->wasZoomed = false;
                drag_->startWidth = width;
                drag_->startHeight = height;
            } else {
                // The drag is a resize, not a move.
                drag_->cancelled = true;
                drag_->armed = false;
                HidePreview();
                return;
            }
        }
    }
    if (drag_->cancelled) return;
    const auto sample = SampleCursor(settings_, systemSnapOn_);
    if (!sample) {
        drag_->candidateZone = Zone::None;
        drag_->armed = false;
        HidePreview();
        return;
    }
    if (sample->sharedEdge) {
        const ULONGLONG now = GetTickCount64();
        if (drag_->candidateZone != sample->zone ||
            drag_->candidateMonitor != sample->monitor.bounds) {
            drag_->candidateZone = sample->zone;
            drag_->candidateMonitor = sample->monitor.bounds;
            drag_->candidateSince = now;
            drag_->armed = false;
            HidePreview();
            return;
        }
        if (now - drag_->candidateSince < SharedEdgeDwellMs) return;  // still dwelling
    }
    drag_->armed = true;
    drag_->armedZone = sample->zone;
    drag_->armedMonitor = sample->monitor;
    ShowPreview(sample->preview);
}

void WindowSnapEngine::EndDrag(bool apply) {
    if (helper_) KillTimer(helper_, DragTimerId);
    HidePreview();
    if (!drag_) return;
    DragState* drag = drag_;
    drag_ = nullptr;
    if (apply && !drag->cancelled && settings_.enabled && settings_.dragSnap &&
        IsWindow(drag->hwnd)) {
        // Final sample at release: the cursor may have left the zone since
        // the last tick (then do not snap), or entered an outer-edge zone
        // within the last tick (then snap). A shared edge only counts when
        // it was already armed by the dwell.
        const auto sample = SampleCursor(settings_, systemSnapOn_);
        if (sample && (!sample->sharedEdge ||
                       (drag->armed && drag->armedZone == sample->zone &&
                        drag->armedMonitor.bounds == sample->monitor.bounds))) {
            ApplyZone(drag->hwnd, sample->zone, sample->monitor);
        }
    }
    delete drag;
}

void WindowSnapEngine::ShowPreview(const Rect& rect) {
    if (!preview_ || rect.Empty()) return;
    // NOACTIVATE + TOPMOST: floats above the dragged window, never takes
    // focus, and WS_EX_TRANSPARENT lets the drag pass through it.
    SetWindowPos(preview_, HWND_TOPMOST, rect.left, rect.top, rect.Width(), rect.Height(),
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(preview_, nullptr, TRUE);
}

void WindowSnapEngine::HidePreview() {
    if (preview_ && IsWindowVisible(preview_)) ShowWindow(preview_, SW_HIDE);
}

void WindowSnapEngine::OnHotkey(unsigned virtualKey) {
    if (!settings_.enabled || !settings_.hotkeys) return;
    const window_snap::HotkeyAction action = window_snap::ActionForHotkey(virtualKey);
    if (action == window_snap::HotkeyAction::None) return;
    HWND hwnd = GetForegroundWindow();
    // Our own manager window may be snapped by hotkey; Dock/island are tool
    // windows and fail eligibility anyway.
    if (!Eligible(hwnd, true)) return;
    if (action == window_snap::HotkeyAction::Restore) {
        RestoreWindow(hwnd);
        return;
    }
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return;
    ApplyZone(hwnd, window_snap::ZoneForAction(action),
              MonitorArea{ToRect(info.rcMonitor), ToRect(info.rcWork)});
}

bool WindowSnapEngine::ApplyZone(HWND hwnd, Zone zone, const MonitorArea& monitor) {
    if (zone == Zone::None || !Eligible(hwnd, true)) return false;
    RECT current{};
    if (!GetWindowRect(hwnd, &current)) return false;
    const Rect currentRect = ToRect(current);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    const auto rememberPreSnap = [&] {
        // Keep the original pre-snap rectangle across repeated snaps
        // (left half -> right half -> restore goes home, not to the left
        // half). Overwrite only when the window has clearly been moved by
        // hand since: it no longer sits on any snap rectangle here.
        const auto existing = saved_->byWindow.find(hwnd);
        if (existing != saved_->byWindow.end() && existing->second.pid == pid) {
            const auto insets = FrameInsetsFor(hwnd);
            static constexpr Zone kZones[] = {Zone::LeftHalf, Zone::RightHalf,
                                              Zone::TopLeftQuarter, Zone::TopRightQuarter,
                                              Zone::BottomLeftQuarter, Zone::BottomRightQuarter};
            for (Zone candidate : kZones) {
                const Rect snapped = window_snap::ExpandForFrame(
                    window_snap::SnapRect(candidate, monitor.work, settings_.gapPx), insets);
                if (window_snap::AlreadySnapped(currentRect, snapped,
                                                AlreadySnappedTolerancePx)) {
                    return;
                }
            }
        }
        if (saved_->byWindow.size() >= kMaxSavedRects) {
            for (auto it = saved_->byWindow.begin(); it != saved_->byWindow.end();) {
                it = IsWindow(it->first) ? std::next(it) : saved_->byWindow.erase(it);
            }
            if (saved_->byWindow.size() >= kMaxSavedRects) saved_->byWindow.clear();
        }
        saved_->byWindow[hwnd] = SavedRect{pid, currentRect};
    };

    if (zone == Zone::TopMaximize) {
        if (IsZoomed(hwnd)) return true;
        rememberPreSnap();
        // A real maximize (not sized-to-work-area): the taskbar stays
        // visible, restore works, and the gap setting does not apply.
        ShowWindow(hwnd, SW_MAXIMIZE);
        return IsZoomed(hwnd) != FALSE;
    }

    const Rect target = window_snap::SnapRect(zone, monitor.work, settings_.gapPx);
    if (target.Empty()) return false;
    const Rect expanded = window_snap::ExpandForFrame(target, FrameInsetsFor(hwnd));
    if (!IsZoomed(hwnd) &&
        window_snap::AlreadySnapped(currentRect, expanded, AlreadySnappedTolerancePx)) {
        return true;  // e.g. system Snap already put it there in forced mode
    }
    rememberPreSnap();
    if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    // NOZORDER/NOACTIVATE: only geometry changes. A higher-integrity
    // (elevated) window refuses this under UIPI; that surfaces as false.
    return SetWindowPos(hwnd, nullptr, expanded.left, expanded.top, expanded.Width(),
                        expanded.Height(), SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
}

bool WindowSnapEngine::RestoreWindow(HWND hwnd) {
    const auto it = saved_->byWindow.find(hwnd);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (it != saved_->byWindow.end() && it->second.pid == pid) {
        const Rect rect = it->second.rect;
        saved_->byWindow.erase(it);
        if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        return SetWindowPos(hwnd, nullptr, rect.left, rect.top, rect.Width(), rect.Height(),
                            SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    }
    if (IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
        return IsZoomed(hwnd) == FALSE;
    }
    return false;
}

LRESULT CALLBACK WindowSnapEngine::HelperProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<WindowSnapEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<WindowSnapEngine*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
        if (message == WM_TIMER && w == DragTimerId) {
            self->OnDragTick();
            return 0;
        }
        if (message == WM_HOTKEY) {
            self->OnHotkey(static_cast<unsigned>(HIWORD(l)));
            return 0;
        }
        if (message == WM_SETTINGCHANGE) {
            self->RefreshSystemSnap();
            return 0;
        }
    }
    if (message == WM_NCDESTROY) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, message, w, l);
}

LRESULT CALLBACK WindowSnapEngine::PreviewProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd, &paint);
            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect(dc, &client, GetSysColorBrush(COLOR_HIGHLIGHT));
            if (HBRUSH border = CreateSolidBrush(RGB(0, 90, 200))) {
                FrameRect(dc, &client, border);
                DeleteObject(border);
            }
            EndPaint(hwnd, &paint);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, message, w, l);
    }
}

}  // namespace lume::platform::windows
