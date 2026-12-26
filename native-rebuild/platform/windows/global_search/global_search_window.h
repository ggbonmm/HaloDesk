#pragma once
#include <windows.h>
#include <memory>
#include <string>

namespace lume::platform::windows {

// Spotlight-style global quick search: a native glass capsule summoned by a
// global hotkey (Alt+Space by default) that searches installed applications
// (Start Menu shortcuts) plus files and folders under Desktop, Documents and
// Downloads. Enter opens the selection, Esc dismisses, arrow keys move.
//
// The index is built on a background thread from plain filesystem scans (no
// package-identity APIs), cached on disk next to the other settings, and
// refreshed when stale or when the box is opened after a quiet period.
// Matching/ranking lives in core/global_search so it stays unit-testable.
//
// All methods must be called on the thread that owns the shell message loop;
// the hotkey and the window live on that thread.
class GlobalSearchWindow final {
public:
    explicit GlobalSearchWindow(HINSTANCE instance);
    ~GlobalSearchWindow();
    GlobalSearchWindow(const GlobalSearchWindow&) = delete;
    GlobalSearchWindow& operator=(const GlobalSearchWindow&) = delete;

    // Applies the settings toggle and hotkey. `cachePath` is the UTF-8 path of
    // the index cache file; empty keeps the index in memory only. Safe to
    // call repeatedly; only actual changes re-register the hotkey or rescan.
    void Configure(bool enabled, std::string hotkey, std::string cachePath, bool english);
    // Unregisters the hotkey, stops the indexer and destroys the window.
    void Shutdown();
    // True while enabled with a live window (the hotkey may still have failed
    // to register when another program owns the combination).
    bool Running() const;
    bool Visible() const;
    void Toggle();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
