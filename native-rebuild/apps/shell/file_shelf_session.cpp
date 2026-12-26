#include "apps/shell/file_shelf_session.h"
#include "platform/windows/file_shelf/file_shelf_window.h"
#include <utility>

namespace lume::shell {

struct FileShelfSession::Impl {
    platform::windows::FileShelfWindow window;
    Impl(HINSTANCE instance, FileShelfSessionOptions options)
        : window(instance, std::move(options.preferencesPath)) {}
};

FileShelfSession::FileShelfSession(HINSTANCE instance, FileShelfSessionOptions options)
    : impl_(std::make_unique<Impl>(instance, std::move(options))) {}
FileShelfSession::~FileShelfSession() { Shutdown(); }
bool FileShelfSession::Restore() { return impl_->window.Restore(); }
void FileShelfSession::Shutdown() { impl_->window.Shutdown(); }
bool FileShelfSession::Running() const { return impl_->window.Running(); }
HWND FileShelfSession::Handle() const { return impl_->window.Handle(); }
bool FileShelfSession::Enabled() const { return impl_->window.Enabled(); }
void FileShelfSession::SetEnabled(bool enabled) { impl_->window.SetEnabled(enabled); }

}  // namespace lume::shell
