#include "platform/windows/screenshot/ocr_engine.h"
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <MemoryBuffer.h>
#include <robuffer.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace lume::platform::windows::capture {
namespace {
using winrt::Windows::Foundation::AsyncStatus;
using Windows::Foundation::IMemoryBufferByteAccess;
using winrt::Windows::Graphics::Imaging::BitmapAlphaMode;
using winrt::Windows::Graphics::Imaging::BitmapBufferAccessMode;
using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
using winrt::Windows::Media::Ocr::OcrEngine;

std::vector<std::wstring> AvailableLanguageTags() {
    std::vector<std::wstring> tags;
    for (const auto& language : OcrEngine::AvailableRecognizerLanguages()) {
        const auto tag = language.LanguageTag();
        if (!tag.empty()) tags.emplace_back(tag.c_str(), tag.size());
    }
    return tags;
}

// Bilinear resample into the size the engine accepts (see OcrPreparedSize).
// Pixels are 0xAARRGGBB; alpha is ignored by the engine.
Image Resample(const Image& source, int width, int height) {
    if (source.width == width && source.height == height) return source;
    Image result{width, height, std::vector<std::uint32_t>(
                                   static_cast<std::size_t>(width) * height)};
    const double scaleX = static_cast<double>(source.width) / width;
    const double scaleY = static_cast<double>(source.height) / height;
    const auto channel = [](std::uint32_t pixel, int shift) {
        return static_cast<double>((pixel >> shift) & 0xff);
    };
    for (int y = 0; y < height; ++y) {
        const double sourceY = std::clamp((y + 0.5) * scaleY - 0.5, 0.0, source.height - 1.0);
        const int y0 = static_cast<int>(sourceY);
        const int y1 = std::min(y0 + 1, source.height - 1);
        const double fractionY = sourceY - y0;
        for (int x = 0; x < width; ++x) {
            const double sourceX =
                std::clamp((x + 0.5) * scaleX - 0.5, 0.0, source.width - 1.0);
            const int x0 = static_cast<int>(sourceX);
            const int x1 = std::min(x0 + 1, source.width - 1);
            const double fractionX = sourceX - x0;
            const std::uint32_t corners[4]{
                source.pixels[static_cast<std::size_t>(y0) * source.width + x0],
                source.pixels[static_cast<std::size_t>(y0) * source.width + x1],
                source.pixels[static_cast<std::size_t>(y1) * source.width + x0],
                source.pixels[static_cast<std::size_t>(y1) * source.width + x1]};
            std::uint32_t pixel = 0xff000000u;
            for (const int shift : {16, 8, 0}) {
                const double top = channel(corners[0], shift) * (1 - fractionX) +
                                   channel(corners[1], shift) * fractionX;
                const double bottom = channel(corners[2], shift) * (1 - fractionX) +
                                      channel(corners[3], shift) * fractionX;
                const auto value = static_cast<std::uint32_t>(
                    std::lround(top * (1 - fractionY) + bottom * fractionY));
                pixel |= std::min<std::uint32_t>(value, 255) << shift;
            }
            result.pixels[static_cast<std::size_t>(y) * width + x] = pixel;
        }
    }
    return result;
}

SoftwareBitmap ToSoftwareBitmap(const Image& image) {
    SoftwareBitmap bitmap(BitmapPixelFormat::Bgra8, image.width, image.height,
                          BitmapAlphaMode::Ignore);
    const auto buffer = bitmap.LockBuffer(BitmapBufferAccessMode::Write);
    const auto reference = buffer.CreateReference();
    const auto access = reference.as<IMemoryBufferByteAccess>();
    BYTE* bytes = nullptr;
    UINT32 capacity = 0;
    if (FAILED(access->GetBuffer(&bytes, &capacity)) || !bytes) return nullptr;
    const auto plane = buffer.GetPlaneDescription(0);
    // Image rows are tightly packed BGRA in memory, matching Bgra8; only the
    // destination stride may be wider.
    for (int y = 0; y < image.height; ++y) {
        BYTE* destination = bytes + plane.StartIndex +
                            static_cast<std::size_t>(y) * plane.Stride;
        const auto* source = reinterpret_cast<const BYTE*>(
            image.pixels.data() + static_cast<std::size_t>(y) * image.width);
        if (destination + static_cast<std::size_t>(image.width) * 4 > bytes + capacity)
            return nullptr;
        std::memcpy(destination, source, static_cast<std::size_t>(image.width) * 4);
    }
    return bitmap;
}

std::wstring ChinesePackHint() {
    return L"未检测到中文 OCR 语言包。安装方法：打开 Windows「设置 → 应用 → 可选功能」，"
           L"添加「中文（简体）光学字符识别」；或在「设置 → 时间和语言 → 语言和区域」"
           L"添加中文（简体）语言包。安装后重新截图识别即可。";
}

// --- OCR result viewer -----------------------------------------------------
struct OcrViewer {
    HWND window = nullptr, edit = nullptr, header = nullptr;
    std::wstring text;
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<OcrViewer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<OcrViewer*>(
                reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        switch (message) {
        case WM_SIZE: {
            const int width = LOWORD(l), height = HIWORD(l);
            const int margin = 12, headerHeight = 44, buttonHeight = 32;
            MoveWindow(self->header, margin, margin, width - margin * 2, headerHeight, TRUE);
            MoveWindow(self->edit, margin, margin + headerHeight, width - margin * 2,
                       std::max(40, height - headerHeight - buttonHeight - margin * 3), TRUE);
            MoveWindow(GetDlgItem(hwnd, 1), width - margin - 200,
                       height - margin - buttonHeight, 92, buttonHeight, TRUE);
            MoveWindow(GetDlgItem(hwnd, 2), width - margin - 92,
                       height - margin - buttonHeight, 92, buttonHeight, TRUE);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(w) == 1) {
                if (!CopyText(hwnd, self->text)) MessageBeep(MB_ICONWARNING);
                return 0;
            }
            if (LOWORD(w) == 2) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) DestroyWindow(hwnd);
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            delete self;
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

void ShowOcrViewer(HWND owner, const std::wstring& headerText, const std::wstring& text) {
    constexpr wchar_t ViewerClass[] = L"LumeOcrResult";
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpszClassName = ViewerClass;
    wc.lpfnWndProc = OcrViewer::Proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        MessageBoxW(owner, text.c_str(), L"HaloDesk 文字识别", MB_OK);
        return;
    }
    auto viewer = std::make_unique<OcrViewer>();
    viewer->text = text;
    RECT anchor{0, 0, 560, 420};
    if (owner && IsWindow(owner)) GetWindowRect(owner, &anchor);
    const int width = 560, height = 420;
    // Unowned on purpose: closing the editor or pin that produced the text
    // must not close the result the user is still reading.
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, ViewerClass,
                                L"HaloDesk 文字识别",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
                                anchor.left, anchor.top, width, height, nullptr,
                                nullptr, instance, viewer.get());
    if (!hwnd) {
        MessageBoxW(owner, text.c_str(), L"HaloDesk 文字识别", MB_OK);
        return;
    }
    viewer.release();  // The window owns it from here (WM_NCDESTROY deletes).
    auto* self = reinterpret_cast<OcrViewer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const auto child = [&](const wchar_t* type, const wchar_t* label, DWORD style, int id) {
        return CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                               hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                               instance, nullptr);
    };
    self->header = child(L"STATIC", headerText.c_str(), SS_LEFT, 3);
    self->edit = child(L"EDIT", L"",
                       WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                           WS_VSCROLL,
                       4);
    child(L"BUTTON", L"复制文字", BS_PUSHBUTTON, 1);
    child(L"BUTTON", L"关闭", BS_PUSHBUTTON, 2);
    // EDIT controls display \r\n line breaks; the clipboard keeps \n.
    std::wstring display;
    for (const wchar_t c : text) {
        if (c == L'\n') display += L"\r\n";
        else display.push_back(c);
    }
    SetWindowTextW(self->edit, display.c_str());
    RECT client{};
    GetClientRect(hwnd, &client);
    SendMessageW(hwnd, WM_SIZE, 0, MAKELPARAM(client.right, client.bottom));
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(self->edit);
    SendMessageW(self->edit, EM_SETSEL, 0, -1);
}
}  // namespace

screenshot::OcrLanguageChoice AvailableOcrLanguage() {
    try {
        return screenshot::ChooseOcrLanguage(AvailableLanguageTags());
    } catch (...) {
        return {};
    }
}

OcrOutcome RecognizeText(const Image& image) {
    OcrOutcome outcome;
    try {
        if (!image.Valid()) return outcome;
        const auto choice = screenshot::ChooseOcrLanguage(AvailableLanguageTags());
        outcome.chineseAvailable = choice.chineseAvailable;
        if (!choice.found) {
            outcome.status = OcrStatus::NoLanguage;
            return outcome;
        }
        outcome.languageTag = choice.tag;
        auto engine = OcrEngine::TryCreateFromLanguage(
            winrt::Windows::Globalization::Language(winrt::hstring(choice.tag)));
        if (!engine) engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            outcome.status = OcrStatus::NoLanguage;
            return outcome;
        }
        const int maxDimension = static_cast<int>(OcrEngine::MaxImageDimension());
        const auto prepared =
            screenshot::OcrPreparedSize(image.width, image.height, maxDimension);
        if (prepared.width <= 0) return outcome;
        const Image scaled = Resample(image, prepared.width, prepared.height);
        const SoftwareBitmap bitmap = ToSoftwareBitmap(scaled);
        if (!bitmap) return outcome;
        auto operation = engine.RecognizeAsync(bitmap);
        const ULONGLONG deadline = GetTickCount64() + 30000;
        while (operation.Status() == AsyncStatus::Started &&
               GetTickCount64() < deadline)
            Sleep(10);
        if (operation.Status() != AsyncStatus::Completed) {
            if (operation.Status() == AsyncStatus::Started) operation.Cancel();
            return outcome;
        }
        std::vector<std::wstring> lines;
        for (const auto& line : operation.get().Lines()) {
            const auto text = line.Text();
            lines.emplace_back(text.c_str(), text.size());
        }
        outcome.text = screenshot::JoinOcrLines(lines);
        outcome.status = outcome.text.empty() ? OcrStatus::EmptyText : OcrStatus::Ok;
        return outcome;
    } catch (...) {
        outcome.status = OcrStatus::Failed;
        outcome.text.clear();
        return outcome;
    }
}

void RecognizeTextAsync(HWND notify, UINT message, Image image) {
    const auto post = [notify, message](OcrOutcome outcome) {
        auto* heap = new (std::nothrow) OcrOutcome(std::move(outcome));
        if (!heap) return;
        if (!notify || !PostMessageW(notify, message, 0,
                                     reinterpret_cast<LPARAM>(heap)))
            delete heap;
    };
    try {
        std::thread([post, image = std::move(image)]() mutable {
            OcrOutcome outcome;
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                outcome = RecognizeText(image);
                winrt::uninit_apartment();
            } catch (...) {
                outcome.status = OcrStatus::Failed;
            }
            post(std::move(outcome));
        }).detach();
    } catch (...) {
        post(OcrOutcome{});
    }
}

bool CopyText(HWND owner, const std::wstring& text) {
    if ((owner && !IsWindow(owner)) || text.empty()) return false;
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!block) return false;
    void* data = GlobalLock(block);
    if (!data) {
        GlobalFree(block);
        return false;
    }
    std::memcpy(data, text.c_str(), bytes);
    GlobalUnlock(block);
    if (!OpenClipboard(owner)) {
        GlobalFree(block);
        return false;
    }
    const bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block);
    CloseClipboard();
    if (!ok) GlobalFree(block);
    return ok;
}

void HandleOcrOutcome(HWND owner, const OcrOutcome& outcome) {
    switch (outcome.status) {
    case OcrStatus::Ok: {
        const bool copied = CopyText(owner, outcome.text);
        std::wstring header = copied ? L"识别完成，文字已复制到剪贴板。"
                                     : L"识别完成（复制到剪贴板失败，可手动复制）。";
        if (!outcome.languageTag.empty())
            header += L" 识别语言：" + outcome.languageTag + L"。";
        if (!outcome.chineseAvailable) header += L"\n" + ChinesePackHint();
        ShowOcrViewer(owner, header, outcome.text);
        return;
    }
    case OcrStatus::EmptyText: {
        std::wstring message = L"没有识别到文字。可以换一个更清晰、文字更大的区域再试。";
        if (!outcome.chineseAvailable) message += L"\n\n" + ChinesePackHint();
        MessageBoxW(owner, message.c_str(), L"HaloDesk 文字识别",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    case OcrStatus::NoLanguage:
        MessageBoxW(owner,
                    (L"这台电脑没有可用的 OCR 识别语言，无法识别文字。\n\n" +
                     ChinesePackHint())
                        .c_str(),
                    L"HaloDesk 文字识别", MB_OK | MB_ICONWARNING);
        return;
    case OcrStatus::Failed:
        MessageBoxW(owner, L"文字识别失败，请重试。", L"HaloDesk 文字识别",
                    MB_OK | MB_ICONWARNING);
        return;
    }
}
}
