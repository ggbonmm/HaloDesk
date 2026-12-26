#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "platform/windows/global_search/global_search_window.h"
#include "core/dock/dock_model.h"
#include "core/global_search/global_search.h"
#include "platform/windows/text_util.h"
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lume::platform::windows {
namespace {

using namespace lume::global_search;

constexpr wchar_t kWindowClass[] = L"LumeGlobalSearchCapsule";
constexpr int kHotkeyId = 0x7E1;
constexpr UINT kIndexReadyMessage = WM_APP + 0x7E1;
constexpr std::size_t kMaxResults = 8;
constexpr std::size_t kMaxIndexEntries = 20000;
constexpr std::int64_t kCacheTtlSeconds = 6 * 3600;
constexpr std::int64_t kRescanQuietSeconds = 600;

std::int64_t NowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::wstring KnownFolder(const KNOWNFOLDERID& id) {
    PWSTR path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) out = path;
    if (path) CoTaskMemFree(path);
    return out;
}

std::int64_t FileTimeToUnix(const FILETIME& time) {
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    constexpr std::uint64_t kEpochDelta100ns = 116444736000000000ULL;
    if (value.QuadPart <= kEpochDelta100ns) return 0;
    return static_cast<std::int64_t>((value.QuadPart - kEpochDelta100ns) / 10000000ULL);
}

struct ScanRoot {
    std::wstring folder;
    int maxDepth = 4;
    std::size_t cap = 4000;
    bool applicationsOnly = false;  // Start Menu: shortcuts only
};

void ScanFolder(const ScanRoot& root, const std::wstring& folder, int depth,
                const std::atomic<bool>& cancelled, std::vector<Entry>& out) {
    if (cancelled || out.size() >= kMaxIndexEntries) return;
    WIN32_FIND_DATAW found{};
    const HANDLE handle = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (handle == INVALID_HANDLE_VALUE) return;
    do {
        if (cancelled || out.size() >= kMaxIndexEntries) break;
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L"..") continue;
        const DWORD attributes = found.dwFileAttributes;
        if (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        const std::wstring path = folder + L"\\" + name;
        const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (directory) {
            // Never follow junctions/symlinks: they can loop back to an
            // ancestor and blow the index up with duplicates.
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if (!root.applicationsOnly && !IsIndexNoiseName(text::Utf8(name))) {
                Entry entry;
                entry.path = text::Utf8(path);
                entry.kind = Kind::Folder;
                entry.name = DisplayNameFromPath(entry.path, entry.kind);
                entry.modified = FileTimeToUnix(found.ftLastWriteTime);
                if (!entry.name.empty() && !entry.path.empty()) out.push_back(std::move(entry));
            }
            if (depth < root.maxDepth) ScanFolder(root, path, depth + 1, cancelled, out);
            continue;
        }
        const std::string utf8Name = text::Utf8(name);
        if (IsIndexNoiseName(utf8Name)) continue;
        const auto extension = ExtensionOf(utf8Name);
        const bool shortcut = extension == "lnk" || extension == "url";
        if (root.applicationsOnly && !shortcut) continue;
        Entry entry;
        entry.path = text::Utf8(path);
        entry.kind = shortcut || extension == "exe" ? Kind::Application : Kind::File;
        entry.name = DisplayNameFromPath(entry.path, entry.kind);
        entry.modified = FileTimeToUnix(found.ftLastWriteTime);
        if (!entry.name.empty() && !entry.path.empty()) out.push_back(std::move(entry));
    } while (FindNextFileW(handle, &found));
    FindClose(handle);
}

std::vector<Entry> ScanIndex(const std::atomic<bool>& cancelled) {
    const ScanRoot roots[] = {
        {KnownFolder(FOLDERID_Programs), 6, 2000, true},
        {KnownFolder(FOLDERID_CommonPrograms), 6, 2000, true},
        {KnownFolder(FOLDERID_Desktop), 3, 3000, false},
        {KnownFolder(FOLDERID_PublicDesktop), 3, 1000, false},
        {KnownFolder(FOLDERID_Documents), 6, 8000, false},
        {KnownFolder(FOLDERID_Downloads), 4, 4000, false},
    };
    std::vector<Entry> out;
    for (const auto& root : roots) {
        if (cancelled || root.folder.empty()) continue;
        std::vector<Entry> part;
        ScanFolder(root, root.folder, 0, cancelled, part);
        if (part.size() > root.cap) part.resize(root.cap);
        out.insert(out.end(), std::make_move_iterator(part.begin()),
                   std::make_move_iterator(part.end()));
    }
    return Dedupe(std::move(out));
}

}  // namespace

struct GlobalSearchWindow::Impl {
    explicit Impl(HINSTANCE value) : instance(value) {}
    ~Impl() { Shutdown(); }

    HINSTANCE instance = nullptr;
    HWND window = nullptr;
    HWND edit = nullptr;
    bool enabled = false;
    bool english = false;
    std::string hotkey;
    std::string cachePath;
    bool hotkeyRegistered = false;
    bool visible = false;
    unsigned dpi = 96;

    std::mutex mutex;
    std::vector<Entry> entries;
    std::int64_t builtAt = 0;
    std::int64_t lastScanAt = 0;
    bool cacheLoaded = false;
    std::atomic<bool> cacheDirty{false};

    std::thread worker;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> workerRunning{false};

    std::vector<Entry> results;
    int selected = -1;
    bool indexing = false;

    HFONT editFont = nullptr;
    HFONT nameFont = nullptr;
    HFONT pathFont = nullptr;
    HBRUSH backgroundBrush = nullptr;
    std::unordered_map<std::string, HICON> icons;

    int Scale(int value) const { return MulDiv(value, static_cast<int>(dpi), 96); }
    int Width() const { return Scale(640); }
    int HeaderHeight() const { return Scale(58); }
    int RowHeight() const { return Scale(46); }
    int FooterHeight() const { return Scale(24); }
    int Height() const {
        const int rows = static_cast<int>(std::max<std::size_t>(results.size(), 1));
        return HeaderHeight() + rows * RowHeight() + FooterHeight() + Scale(10);
    }

    void Configure(bool wantEnabled, std::string wantHotkey, std::string wantCachePath,
                   bool wantEnglish) {
        const bool languageChanged = english != wantEnglish;
        english = wantEnglish;
        if (!wantCachePath.empty()) cachePath = std::move(wantCachePath);
        if (!wantEnabled) {
            if (enabled || window) Shutdown();
            enabled = false;
            hotkey = std::move(wantHotkey);
            return;
        }
        const bool hotkeyChanged = hotkey != wantHotkey;
        hotkey = std::move(wantHotkey);
        enabled = true;
        if (!EnsureWindow()) return;
        if (languageChanged) ApplyCueBanner();
        if (hotkeyChanged || !hotkeyRegistered) RegisterHotkey();
        LoadCacheOnce();
        const std::int64_t now = NowSeconds();
        bool stale = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            stale = IndexStale(builtAt, now, kCacheTtlSeconds);
        }
        if (stale) StartScan();
    }

    void Shutdown() {
        enabled = false;
        cancelled = true;
        if (worker.joinable()) worker.join();
        workerRunning = false;
        if (window) {
            if (hotkeyRegistered) UnregisterHotKey(window, kHotkeyId);
            hotkeyRegistered = false;
            if (cacheDirty) SaveCache();
            DestroyWindow(window);
            window = nullptr;
            edit = nullptr;
        }
        visible = false;
        indexing = false;
        for (auto& item : icons) DestroyIcon(item.second);
        icons.clear();
        if (editFont) { DeleteObject(editFont); editFont = nullptr; }
        if (nameFont) { DeleteObject(nameFont); nameFont = nullptr; }
        if (pathFont) { DeleteObject(pathFont); pathFont = nullptr; }
        if (backgroundBrush) { DeleteObject(backgroundBrush); backgroundBrush = nullptr; }
    }

    bool EnsureWindow() {
        if (window) return true;
        static bool classRegistered = false;
        if (!classRegistered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &Impl::WindowProc;
            wc.hInstance = instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kWindowClass;
            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return false;
            classRegistered = true;
        }
        cancelled = false;
        window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, kWindowClass,
                                 L"HaloDesk Search", WS_POPUP, 0, 0, Width(), Height(), nullptr,
                                 nullptr, instance, this);
        if (!window) return false;
        SetLayeredWindowAttributes(window, 0, 242, LWA_ALPHA);
        dpi = GetDpiForWindow(window);
        if (!dpi) dpi = 96;
        backgroundBrush = CreateSolidBrush(RGB(24, 24, 32));
        CreateFonts();
        edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                               0, 0, 10, 10, window, nullptr, instance, nullptr);
        if (edit) {
            SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(editFont), TRUE);
            SetWindowSubclass(edit, &Impl::EditProc, 1, reinterpret_cast<DWORD_PTR>(this));
            ApplyCueBanner();
        }
        Resize();
        return true;
    }

    void CreateFonts() {
        if (editFont) DeleteObject(editFont);
        if (nameFont) DeleteObject(nameFont);
        if (pathFont) DeleteObject(pathFont);
        const auto make = [this](int points, int weight) {
            return CreateFontW(-MulDiv(points, static_cast<int>(dpi), 72), 0, 0, 0, weight,
                               FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                               L"Microsoft YaHei UI");
        };
        editFont = make(15, FW_NORMAL);
        nameFont = make(12, FW_SEMIBOLD);
        pathFont = make(9, FW_NORMAL);
    }

    void ApplyCueBanner() {
        if (!edit) return;
        SendMessageW(edit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(english ? L"Search apps, files and folders"
                                                       : L"搜索应用、文件和文件夹"));
    }

    void RegisterHotkey() {
        if (!window) return;
        if (hotkeyRegistered) {
            UnregisterHotKey(window, kHotkeyId);
            hotkeyRegistered = false;
        }
        const auto spec = dock::ParseHotkeyString(hotkey);
        if (!spec.valid) return;  // empty/invalid hotkey: toggle stays off
        UINT modifiers = MOD_NOREPEAT;
        if (spec.modifiers & 1) modifiers |= MOD_ALT;
        if (spec.modifiers & 2) modifiers |= MOD_CONTROL;
        if (spec.modifiers & 4) modifiers |= MOD_SHIFT;
        if (spec.modifiers & 8) modifiers |= MOD_WIN;
        hotkeyRegistered = RegisterHotKey(window, kHotkeyId, modifiers, spec.vk) != FALSE;
        if (!hotkeyRegistered)
            OutputDebugStringW(L"HaloDesk global search: hotkey already owned by another program\n");
    }

    void LoadCacheOnce() {
        if (cacheLoaded || cachePath.empty()) return;
        cacheLoaded = true;
        std::ifstream input(std::filesystem::u8path(cachePath), std::ios::binary);
        if (!input) return;
        const std::string bytes{std::istreambuf_iterator<char>(input),
                                std::istreambuf_iterator<char>()};
        auto parsed = ParseIndex(bytes);
        if (parsed.entries.empty()) return;
        std::lock_guard<std::mutex> lock(mutex);
        entries = Dedupe(std::move(parsed.entries));
        builtAt = parsed.builtAt;
    }

    void SaveCache() {
        if (cachePath.empty()) return;
        std::string bytes;
        {
            std::lock_guard<std::mutex> lock(mutex);
            bytes = SerializeIndex(entries, builtAt);
            cacheDirty = false;
        }
        const auto target = std::filesystem::u8path(cachePath);
        std::error_code error;
        if (target.has_parent_path())
            std::filesystem::create_directories(target.parent_path(), error);
        const auto temporary = target.wstring() + L".tmp";
        {
            std::ofstream output(std::filesystem::path(temporary),
                                 std::ios::binary | std::ios::trunc);
            if (!output) return;
            output << bytes;
            if (!output) return;
        }
        MoveFileExW(temporary.c_str(), target.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }

    void StartWorker(std::function<void()> job) {
        if (workerRunning) return;
        if (worker.joinable()) worker.join();
        cancelled = false;
        workerRunning = true;
        worker = std::thread([this, job = std::move(job)] {
            job();
            workerRunning = false;
        });
    }

    void StartScan() {
        if (workerRunning) return;
        indexing = true;
        const HWND target = window;
        StartWorker([this, target] {
            auto fresh = ScanIndex(cancelled);
            if (cancelled) return;
            {
                std::lock_guard<std::mutex> lock(mutex);
                CarryUseCounts(entries, fresh);
                entries = std::move(fresh);
                builtAt = NowSeconds();
                lastScanAt = builtAt;
                cacheDirty = true;
            }
            SaveCache();
            if (target && IsWindow(target)) PostMessageW(target, kIndexReadyMessage, 0, 0);
        });
    }

    void SaveCacheAsync() {
        if (!cacheDirty || workerRunning) return;
        StartWorker([this] { SaveCache(); });
    }

    void Toggle() {
        if (!enabled || !window) return;
        if (visible) Hide();
        else Show();
    }

    void Show() {
        LoadCacheOnce();
        const std::int64_t now = NowSeconds();
        bool quiet = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            quiet = lastScanAt == 0 || now - lastScanAt > kRescanQuietSeconds;
        }
        if (quiet) StartScan();
        if (edit) SetWindowTextW(edit, L"");
        RefreshResults();
        POINT cursor{};
        GetCursorPos(&cursor);
        const HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        RECT work{0, 0, 1920, 1080};
        if (monitor && GetMonitorInfoW(monitor, &info)) work = info.rcWork;
        const int width = (std::min)(Width(), static_cast<int>(work.right - work.left) - Scale(32));
        const int x = work.left + (work.right - work.left - width) / 2;
        const int y = work.top + (work.bottom - work.top) * 16 / 100;
        SetWindowPos(window, HWND_TOPMOST, x, y, width, Height(), SWP_SHOWWINDOW);
        visible = true;
        Resize();  // syncs the edit width and the rounded region
        SetForegroundWindow(window);
        if (edit) SetFocus(edit);
        InvalidateRect(window, nullptr, FALSE);
    }

    void Hide() {
        if (!visible) return;
        visible = false;
        ShowWindow(window, SW_HIDE);
        SaveCacheAsync();
    }

    void Resize() {
        if (!window) return;
        RECT rect{};
        GetWindowRect(window, &rect);
        const int width = rect.right > rect.left ? rect.right - rect.left : Width();
        SetWindowPos(window, nullptr, 0, 0, width, Height(),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        ApplyRegion(width);
        if (edit) {
            const int pad = Scale(10);
            MoveWindow(edit, pad + Scale(34), Scale(13), width - pad * 2 - Scale(34),
                       Scale(32), TRUE);
        }
    }

    void ApplyRegion(int width) {
        const int radius = Scale(18);
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, Height() + 1, radius * 2, radius * 2);
        if (region) SetWindowRgn(window, region, TRUE);  // window owns the region
    }

    std::string Query() const {
        if (!edit) return {};
        const int length = GetWindowTextLengthW(edit);
        if (length <= 0) return {};
        std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
        GetWindowTextW(edit, text.data(), length + 1);
        text.resize(static_cast<std::size_t>(length));
        return text::Utf8(text);
    }

    void RefreshResults() {
        const auto query = Query();
        std::vector<Entry> next;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (const auto index : Rank(entries, query, kMaxResults))
                next.push_back(entries[index]);
        }
        results = std::move(next);
        selected = results.empty() ? -1 : 0;
        if (visible) Resize();
        if (window) InvalidateRect(window, nullptr, FALSE);
    }

    HICON IconFor(const Entry& entry) {
        const auto found = icons.find(entry.path);
        if (found != icons.end()) return found->second;
        if (icons.size() >= 256) {
            for (auto& item : icons) DestroyIcon(item.second);
            icons.clear();
        }
        SHFILEINFOW info{};
        const auto wide = text::Wide(entry.path);
        const UINT flags = SHGFI_ICON | SHGFI_SMALLICON;
        HICON icon = nullptr;
        if (SHGetFileInfoW(wide.c_str(), 0, &info, sizeof(info), flags)) icon = info.hIcon;
        if (!icon) {
            const DWORD attributes = entry.kind == Kind::Folder ? FILE_ATTRIBUTE_DIRECTORY
                                                                : FILE_ATTRIBUTE_NORMAL;
            if (SHGetFileInfoW(wide.c_str(), attributes, &info, sizeof(info),
                               flags | SHGFI_USEFILEATTRIBUTES))
                icon = info.hIcon;
        }
        icons.emplace(entry.path, icon);
        return icon;
    }

    void LaunchSelected() {
        if (selected < 0 || selected >= static_cast<int>(results.size())) return;
        const Entry entry = results[static_cast<std::size_t>(selected)];
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (RecordUse(entries, entry.path)) cacheDirty = true;
        }
        Hide();  // persists the use count in the background
        const auto wide = text::Wide(entry.path);
        std::wstring directory;
        const auto slash = wide.find_last_of(L"\\/");
        if (slash != std::wstring::npos) directory = wide.substr(0, slash);
        const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(
            nullptr, L"open", wide.c_str(), nullptr,
            directory.empty() ? nullptr : directory.c_str(), SW_SHOWNORMAL));
        if (result <= 32) {
            // Stale index entry (file moved/deleted): drop it and rescan soon.
            std::lock_guard<std::mutex> lock(mutex);
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                                         [&](const Entry& item) {
                                             return PathKey(item.path) == PathKey(entry.path);
                                         }),
                          entries.end());
            lastScanAt = 0;
            cacheDirty = true;
        }
    }

    void Move(int delta) {
        if (results.empty()) return;
        selected = MoveSelection(selected, static_cast<int>(results.size()), delta);
        InvalidateRect(window, nullptr, FALSE);
    }

    int RowAt(int y) const {
        const int top = HeaderHeight();
        if (y < top) return -1;
        const int row = (y - top) / RowHeight();
        return row < static_cast<int>(results.size()) ? row : -1;
    }

    void Paint() {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        const HDC memory = CreateCompatibleDC(dc);
        const HBITMAP bitmap = CreateCompatibleBitmap(dc, width, height);
        const HGDIOBJ oldBitmap = SelectObject(memory, bitmap);

        const RECT full{0, 0, width, height};
        FillRect(memory, &full, backgroundBrush);
        SetBkMode(memory, TRANSPARENT);

        // Capsule border.
        const int radius = Scale(18);
        const HPEN border = CreatePen(PS_SOLID, (std::max)(1, Scale(1)), RGB(92, 84, 128));
        const HGDIOBJ oldPen = SelectObject(memory, border);
        const HGDIOBJ oldBrush = SelectObject(memory, GetStockObject(NULL_BRUSH));
        RoundRect(memory, 0, 0, width, height, radius * 2, radius * 2);
        SelectObject(memory, oldBrush);

        // Magnifier glyph in the header.
        const HPEN accent = CreatePen(PS_SOLID, (std::max)(2, Scale(2)), RGB(167, 139, 250));
        SelectObject(memory, accent);
        const int cx = Scale(27), cy = Scale(27), r = Scale(8);
        Ellipse(memory, cx - r, cy - r, cx + r, cy + r);
        MoveToEx(memory, cx + r - Scale(2), cy + r - Scale(2), nullptr);
        LineTo(memory, cx + r + Scale(6), cy + r + Scale(6));
        SelectObject(memory, oldPen);
        DeleteObject(border);
        DeleteObject(accent);

        // Divider under the header.
        const HPEN divider = CreatePen(PS_SOLID, 1, RGB(58, 56, 76));
        SelectObject(memory, divider);
        MoveToEx(memory, Scale(14), HeaderHeight(), nullptr);
        LineTo(memory, width - Scale(14), HeaderHeight());
        SelectObject(memory, oldPen);
        DeleteObject(divider);

        if (results.empty()) {
            RECT textRect{Scale(16), HeaderHeight(), width - Scale(16),
                          HeaderHeight() + RowHeight()};
            SelectObject(memory, nameFont);
            SetTextColor(memory, RGB(150, 148, 168));
            const wchar_t* message = indexing
                ? (english ? L"Building the index…" : L"正在建立索引…")
                : (english ? L"No matches" : L"没有找到匹配项");
            DrawTextW(memory, message, -1, &textRect,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        for (std::size_t i = 0; i < results.size(); ++i) {
            const auto& entry = results[i];
            const int top = HeaderHeight() + static_cast<int>(i) * RowHeight();
            if (static_cast<int>(i) == selected) {
                const HBRUSH selectedBrush = CreateSolidBrush(RGB(62, 52, 108));
                const RECT rowRect{Scale(8), top + Scale(3), width - Scale(8),
                                   top + RowHeight() - Scale(3)};
                const HGDIOBJ previousBrush = SelectObject(memory, selectedBrush);
                const HGDIOBJ previousPen = SelectObject(memory, GetStockObject(NULL_PEN));
                RoundRect(memory, rowRect.left, rowRect.top, rowRect.right, rowRect.bottom,
                          Scale(12), Scale(12));
                SelectObject(memory, previousPen);
                SelectObject(memory, previousBrush);
                DeleteObject(selectedBrush);
            }
            if (const HICON icon = IconFor(entry))
                DrawIconEx(memory, Scale(18), top + (RowHeight() - Scale(24)) / 2, icon,
                           Scale(24), Scale(24), 0, nullptr, DI_NORMAL);
            const int textLeft = Scale(54);
            RECT nameRect{textLeft, top + Scale(5), width - Scale(76), top + Scale(26)};
            SelectObject(memory, nameFont);
            SetTextColor(memory, RGB(242, 241, 248));
            const auto name = text::Wide(entry.name);
            DrawTextW(memory, name.c_str(), -1, &nameRect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            RECT pathRect{textLeft, top + Scale(25), width - Scale(76), top + RowHeight() - Scale(3)};
            SelectObject(memory, pathFont);
            SetTextColor(memory, RGB(150, 148, 168));
            const auto path = text::Wide(entry.path);
            DrawTextW(memory, path.c_str(), -1, &pathRect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            RECT kindRect{width - Scale(72), top + Scale(5), width - Scale(16), top + Scale(26)};
            const wchar_t* kind = entry.kind == Kind::Application
                ? (english ? L"App" : L"应用")
                : entry.kind == Kind::Folder ? (english ? L"Folder" : L"文件夹")
                                             : (english ? L"File" : L"文件");
            DrawTextW(memory, kind, -1, &kindRect,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        RECT footerRect{Scale(16), height - FooterHeight() - Scale(6), width - Scale(16),
                        height - Scale(4)};
        SelectObject(memory, pathFont);
        SetTextColor(memory, RGB(120, 118, 140));
        DrawTextW(memory,
                  english ? L"↑↓ Select · Enter Open · Esc Close"
                          : L"↑↓ 选择 · Enter 打开 · Esc 关闭",
                  -1, &footerRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        BitBlt(dc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
        SelectObject(memory, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(memory);
        EndPaint(window, &paint);
    }

    static LRESULT CALLBACK EditProc(HWND editWindow, UINT message, WPARAM wParam, LPARAM lParam,
                                     UINT_PTR, DWORD_PTR data) {
        auto* self = reinterpret_cast<Impl*>(data);
        if (self) {
            if (message == WM_KEYDOWN) {
                switch (wParam) {
                    case VK_ESCAPE: self->Hide(); return 0;
                    case VK_RETURN: self->LaunchSelected(); return 0;
                    case VK_UP: self->Move(-1); return 0;
                    case VK_DOWN: self->Move(1); return 0;
                    case VK_TAB: self->Move(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0;
                    case VK_PRIOR: self->Move(-static_cast<int>(kMaxResults)); return 0;
                    case VK_NEXT: self->Move(static_cast<int>(kMaxResults)); return 0;
                    default: break;
                }
            }
            if (message == WM_CHAR && (wParam == '\r' || wParam == '\x1b' || wParam == '\t'))
                return 0;  // no error beep for the keys handled above
            if (message == WM_NCDESTROY) RemoveWindowSubclass(editWindow, &Impl::EditProc, 1);
        }
        return DefSubclassProc(editWindow, message, wParam, lParam);
    }

    static LRESULT CALLBACK WindowProc(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(create->lpCreateParams);
            SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(handle, message, wParam, lParam);
        switch (message) {
            case WM_HOTKEY:
                if (static_cast<int>(wParam) == kHotkeyId) self->Toggle();
                return 0;
            case kIndexReadyMessage:
                self->indexing = false;
                if (self->visible) self->RefreshResults();
                return 0;
            case WM_COMMAND:
                if (reinterpret_cast<HWND>(lParam) == self->edit && HIWORD(wParam) == EN_CHANGE)
                    self->RefreshResults();
                return 0;
            case WM_CTLCOLOREDIT: {
                const HDC dc = reinterpret_cast<HDC>(wParam);
                SetTextColor(dc, RGB(242, 241, 248));
                SetBkColor(dc, RGB(24, 24, 32));
                return reinterpret_cast<LRESULT>(self->backgroundBrush);
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                self->Paint();
                return 0;
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE && self->visible &&
                    reinterpret_cast<HWND>(lParam) != self->window)
                    self->Hide();
                return 0;
            case WM_LBUTTONDOWN: {
                const int row = self->RowAt(static_cast<int>(static_cast<short>(HIWORD(lParam))));
                if (row >= 0) {
                    self->selected = row;
                    self->LaunchSelected();
                }
                return 0;
            }
            case WM_MOUSEMOVE: {
                const int row = self->RowAt(static_cast<int>(static_cast<short>(HIWORD(lParam))));
                if (row >= 0 && row != self->selected) {
                    self->selected = row;
                    InvalidateRect(handle, nullptr, FALSE);
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                const int delta = static_cast<short>(HIWORD(wParam));
                if (delta) self->Move(delta > 0 ? -1 : 1);
                return 0;
            }
            case WM_DPICHANGED: {
                self->dpi = HIWORD(wParam);
                if (!self->dpi) self->dpi = 96;
                self->CreateFonts();
                if (self->edit)
                    SendMessageW(self->edit, WM_SETFONT,
                                 reinterpret_cast<WPARAM>(self->editFont), TRUE);
                self->Resize();
                InvalidateRect(handle, nullptr, FALSE);
                return 0;
            }
            case WM_DESTROY:
                if (self->window == handle) {
                    self->window = nullptr;
                    self->edit = nullptr;
                    self->visible = false;
                }
                return 0;
            default:
                return DefWindowProcW(handle, message, wParam, lParam);
        }
    }
};

GlobalSearchWindow::GlobalSearchWindow(HINSTANCE instance)
    : impl_(std::make_unique<Impl>(instance)) {}
GlobalSearchWindow::~GlobalSearchWindow() = default;
void GlobalSearchWindow::Configure(bool enabled, std::string hotkey, std::string cachePath,
                                   bool english) {
    impl_->Configure(enabled, std::move(hotkey), std::move(cachePath), english);
}
void GlobalSearchWindow::Shutdown() { impl_->Shutdown(); }
bool GlobalSearchWindow::Running() const { return impl_->enabled && impl_->window != nullptr; }
bool GlobalSearchWindow::Visible() const { return impl_->visible; }
void GlobalSearchWindow::Toggle() { impl_->Toggle(); }

}  // namespace lume::platform::windows
