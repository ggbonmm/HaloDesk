#pragma once
#include "core/screenshot/ocr_model.h"
#include "platform/windows/screenshot/screenshot_image.h"
#include <windows.h>
#include <cstdint>
#include <string>

namespace lume::platform::windows::capture {
// Local OCR through Windows.Media.Ocr. Recognition runs entirely on this
// machine; the image never leaves the process.
enum class OcrStatus {
    Ok,          // text holds the recognized lines
    EmptyText,   // engine ran but found no text
    NoLanguage,  // no OCR recognizer language is installed at all
    Failed,      // engine error, timeout, or an unusable image
};
struct OcrOutcome {
    OcrStatus status = OcrStatus::Failed;
    std::wstring text;
    // Recognizer actually used (empty when none), and whether any Chinese
    // recognizer exists. When chineseAvailable is false the caller must tell
    // the user how to install the Chinese OCR language pack instead of
    // presenting a fallback-language result as if it were reliable.
    std::wstring languageTag;
    bool chineseAvailable = false;
};

// Which recognizer would be used right now, without recognizing anything.
screenshot::OcrLanguageChoice AvailableOcrLanguage();

// Blocking recognition. Call from a worker thread, never the UI thread.
// Never throws; every failure is reported through the outcome.
OcrOutcome RecognizeText(const Image& image);

// Recognizes on a worker thread, then posts `message` to `notify` with
// lParam pointing at a heap OcrOutcome the receiver must delete. If the
// window is gone by then the outcome is discarded. The image is copied.
void RecognizeTextAsync(HWND notify, UINT message, Image image);

// Copies text to the clipboard as CF_UNICODETEXT.
bool CopyText(HWND owner, const std::wstring& text);

// Standard completion handling shared by the editor and pinned screenshots:
// copies recognized text, shows it in a viewer window, and explains the
// missing-Chinese-language-pack case instead of failing silently.
void HandleOcrOutcome(HWND owner, const OcrOutcome& outcome);
}
