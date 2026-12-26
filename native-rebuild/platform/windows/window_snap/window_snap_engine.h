#pragma once
#include "core/window_snap/window_snap_model.h"
#include <windows.h>
#include <cstddef>

namespace lume::platform::windows {

// Window snap engine (窗口分屏吸附): drag-to-edge half/quarter/maximize with
// a preview, plus Win+Alt+arrow hotkeys, for other applications' windows.
//
// Public APIs only, no injection and no hooks into other processes:
// SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART/END, WINEVENT_OUTOFCONTEXT |
// WINEVENT_SKIPOWNPROCESS) observes drags, a 30ms timer polls the cursor
// while a drag lasts, and SetWindowPos / ShowWindow apply the result.
// Out-of-context WinEvent callbacks arrive on the installing thread, so
// Start/Stop and all state live on the shell's UI thread with its message
// loop. One engine per process (the WinEvent callback finds it through a
// single static pointer).
//
// While Windows' own window arranging (Snap) is on, drag-snap yields (see
// core/window_snap/window_snap_model.h) and only the hotkeys act; the state
// is re-read at every drag start, so toggling the system setting takes
// effect without a restart.
class WindowSnapEngine final {
public:
    explicit WindowSnapEngine(HINSTANCE instance);
    ~WindowSnapEngine();
    WindowSnapEngine(const WindowSnapEngine&) = delete;
    WindowSnapEngine& operator=(const WindowSnapEngine&) = delete;

    // Applies new settings live: starts/stops the hook, hotkeys and any
    // in-flight preview as needed. Safe to call before Start.
    void SetSettings(window_snap::Settings settings);
    const window_snap::Settings& Settings() const { return settings_; }

    // Creates the helper/preview windows and, when enabled, the WinEvent
    // hook and hotkeys. Returns false when the helper window could not be
    // created (the feature then stays inert).
    bool Start();
    // Idempotent; also called by the destructor.
    void Stop();
    bool Running() const { return helper_ != nullptr; }
    // How many of the eight hotkeys registered (a conflict with another app
    // loses that one key only). 0 when hotkeys are off or not started.
    int HotkeysRegistered() const { return hotkeysRegistered_; }
    // Last observed system arranging state; true (yield) until first read.
    bool SystemSnapOn() const { return systemSnapOn_; }

private:
    struct DragState;
    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject,
                                      LONG idChild, DWORD, DWORD);
    static LRESULT CALLBACK HelperProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK PreviewProc(HWND, UINT, WPARAM, LPARAM);

    void RefreshSystemSnap();
    void InstallHook();
    void RemoveHook();
    void RegisterHotkeys();
    void UnregisterHotkeys();
    void OnMoveSizeStart(HWND hwnd);
    void OnMoveSizeEnd(HWND hwnd);
    void OnDragTick();
    void EndDrag(bool apply);
    void ShowPreview(const window_snap::Rect& rect);
    void HidePreview();
    void OnHotkey(unsigned virtualKey);
    // Snaps `hwnd` to `zone` on the given monitor; remembers the pre-snap
    // rectangle for Win+Alt+Down. Returns false when the window is not
    // eligible or the move was refused (e.g. a higher-integrity window).
    bool ApplyZone(HWND hwnd, window_snap::Zone zone, const window_snap::MonitorArea& monitor);
    bool RestoreWindow(HWND hwnd);

    HINSTANCE instance_;
    window_snap::Settings settings_;
    HWND helper_ = nullptr;
    HWND preview_ = nullptr;
    HWINEVENTHOOK hook_ = nullptr;
    int hotkeysRegistered_ = 0;
    bool hotkeyRegistered_[8] = {};
    bool systemSnapOn_ = true;
    DragState* drag_ = nullptr;
    // Pre-snap rectangles by window, for restore. Bounded; entries for
    // destroyed windows are pruned on insert and validated on use (a reused
    // HWND could otherwise restore a stranger to a stale rectangle, so the
    // owning pid is stored alongside).
    struct SavedRect {
        DWORD pid = 0;
        window_snap::Rect rect;
    };
    static constexpr std::size_t kMaxSavedRects = 64;
    // Defined in the .cpp to keep <unordered_map> out of this header.
    struct SavedRects;
    SavedRects* saved_ = nullptr;
};

}  // namespace lume::platform::windows
