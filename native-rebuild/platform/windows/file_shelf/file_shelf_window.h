#pragma once
#include <windows.h>
#include <memory>
#include <string>

namespace lume::platform::windows {

// 文件暂存架: a topmost glass shelf docked to the right screen edge. Collapsed
// it is a slim handle; hovering it, clicking it, or dragging files onto it
// expands the staged list. Files drop in through OLE (IDropTarget via
// OrganizerDropTarget, CF_HDROP / Shell ID list) and drag back out to other
// windows and folders as an OLE drag source publishing CF_HDROP. The staged
// paths and the enabled switch persist in `preferencesPath` (UTF-8 path,
// format in core/file_shelf); files that vanished stay listed, marked 已失效.
// All calls belong on the thread that created the window (the shell UI
// thread); Restore/Shutdown are idempotent.
class FileShelfWindow final {
public:
    FileShelfWindow(HINSTANCE instance, std::string preferencesPath);
    ~FileShelfWindow();
    FileShelfWindow(const FileShelfWindow&) = delete;
    FileShelfWindow& operator=(const FileShelfWindow&) = delete;

    // Loads the persisted shelf and shows the handle. With an empty
    // preferences path the shelf stays off (verification runs, no profile).
    bool Restore();
    void Shutdown();
    bool Running() const;
    HWND Handle() const;

    // The settings switch (default on, persisted). Off shrinks the shelf to a
    // dim edge strip that accepts no drops; right-clicking it re-enables.
    bool Enabled() const;
    void SetEnabled(bool enabled);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
