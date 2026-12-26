#pragma once
#include <windows.h>
#include <memory>
#include <string>

namespace lume::shell {

struct FileShelfSessionOptions {
    // Staged paths + enabled switch, in the settings directory. Empty keeps
    // the shelf off (verification runs supply no profile paths).
    std::string preferencesPath;
};

// 文件暂存架 session: owns the edge shelf window. Restore shows the collapsed
// handle (unless the persisted switch is off); the switch defaults on and is
// also reachable from the shelf's own right-click menu, so a future settings
// page toggle only has to call SetEnabled/Enabled here.
class FileShelfSession final {
public:
    FileShelfSession(HINSTANCE instance, FileShelfSessionOptions options);
    ~FileShelfSession();
    FileShelfSession(const FileShelfSession&) = delete;
    FileShelfSession& operator=(const FileShelfSession&) = delete;

    bool Restore();
    void Shutdown();
    bool Running() const;
    HWND Handle() const;
    bool Enabled() const;
    void SetEnabled(bool enabled);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
