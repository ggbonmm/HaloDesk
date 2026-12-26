#pragma once
#include "platform/windows/screenshot/screenshot_image.h"
#include <functional>
#include <memory>

namespace lume::platform::windows::capture {
struct EditorPorts {
    std::function<bool(Image&,POINT&)> capture;
    std::function<bool(HWND,const Image&)> copy;
    std::function<bool(HWND,const Image&)> save;
    // OCR entry points (Ctrl+Shift+O in the editor, the pin context menu)
    // are hidden when this is false.
    bool ocrEnabled=true;
};
class ScreenshotEditor final {
public:
    // WM_COMMAND IDs follow capture::Command order for native automation/accessibility.
    static constexpr UINT CommandFirst=4200;
    explicit ScreenshotEditor(HINSTANCE,EditorPorts ports={});
    ~ScreenshotEditor();
    ScreenshotEditor(const ScreenshotEditor&)=delete;
    ScreenshotEditor& operator=(const ScreenshotEditor&)=delete;
    // With ocrMode, confirming the selection (Enter or double-click) runs OCR
    // on it instead of copying the image. Starting an already-active editor
    // only updates the mode.
    bool Start(bool ocrMode=false);
    void Stop();
    // Closes every pinned screenshot as well; Stop() alone keeps pins alive.
    void ClosePins();
    bool Active()const;
    HWND Handle()const;
    Image Result()const;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
