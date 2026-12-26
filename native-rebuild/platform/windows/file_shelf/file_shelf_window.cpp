#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "platform/windows/file_shelf/file_shelf_window.h"
#include "core/file_shelf/file_shelf_model.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/text_util.h"
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>
#include <vector>

namespace lume::platform::windows {
namespace {

constexpr wchar_t kClassName[] = L"HaloDeskFileShelf";
constexpr UINT_PTR kCollapseTimer = 1;
constexpr int kMenuClear = 101;
constexpr int kMenuPrune = 102;
constexpr int kMenuToggleEnabled = 103;
constexpr int kMenuCollapse = 104;
constexpr std::size_t kMaxVisibleRows = 9;
constexpr std::uintmax_t kMaxPreferencesBytes = 4 * 1024 * 1024;

bool PathExists(const std::string& path) {
    const std::wstring wide = text::Wide(path);
    return !wide.empty() && GetFileAttributesW(wide.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// --- OLE drag source: publishes the staged files as CF_HDROP -------------

class FormatEnumerator final : public IEnumFORMATETC {
public:
    explicit FormatEnumerator(std::vector<FORMATETC> formats) : formats_(std::move(formats)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IEnumFORMATETC) return E_NOINTERFACE;
        *out = static_cast<IEnumFORMATETC*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC* out, ULONG* fetched) override {
        if (!out) return E_POINTER;
        ULONG done = 0;
        while (done < count && index_ < formats_.size()) out[done++] = formats_[index_++];
        if (fetched) *fetched = done;
        return done == count ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG count) override {
        index_ = std::min<std::size_t>(formats_.size(), index_ + count);
        return index_ < formats_.size() ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Reset() override {
        index_ = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        auto* copy = new FormatEnumerator(formats_);
        copy->index_ = index_;
        *out = copy;
        return S_OK;
    }

private:
    std::atomic<ULONG> references_{1};
    std::vector<FORMATETC> formats_;
    std::size_t index_ = 0;
};

CLIPFORMAT PreferredDropEffectFormat() {
    static const CLIPFORMAT format = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    return format;
}

class HDropDataObject final : public IDataObject {
public:
    explicit HDropDataObject(std::vector<std::wstring> paths) : paths_(std::move(paths)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDataObject) return E_NOINTERFACE;
        *out = static_cast<IDataObject*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (!format || format->ptd || format->dwAspect != DVASPECT_CONTENT || format->lindex != -1 ||
            !(format->tymed & TYMED_HGLOBAL))
            return DV_E_FORMATETC;
        return format->cfFormat == CF_HDROP || format->cfFormat == PreferredDropEffectFormat()
                   ? S_OK
                   : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (!medium) return E_POINTER;
        *medium = {};
        if (QueryGetData(format) != S_OK) return DV_E_FORMATETC;
        if (format->cfFormat == PreferredDropEffectFormat()) {
            const DWORD effect = DROPEFFECT_COPY;
            return FillMedium(medium, &effect, sizeof(effect));
        }
        std::size_t units = 1;  // final empty string terminates the list
        for (const std::wstring& path : paths_) units += path.size() + 1;
        const std::size_t bytes = sizeof(DROPFILES) + units * sizeof(wchar_t);
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!memory) return E_OUTOFMEMORY;
        auto* block = static_cast<unsigned char*>(GlobalLock(memory));
        if (!block) {
            GlobalFree(memory);
            return E_OUTOFMEMORY;
        }
        DROPFILES header{};
        header.pFiles = sizeof(DROPFILES);
        header.fWide = TRUE;
        std::memcpy(block, &header, sizeof(header));
        auto* cursor = reinterpret_cast<wchar_t*>(block + sizeof(DROPFILES));
        for (const std::wstring& path : paths_) {
            std::memcpy(cursor, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
            cursor += path.size() + 1;
        }
        *cursor = L'\0';
        GlobalUnlock(memory);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM* medium, BOOL release) override {
        // Targets report the performed effect back through SetData; accept
        // and ignore it so the drop itself is never failed by the report.
        if (release && medium) ReleaseStgMedium(medium);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET) return E_NOTIMPL;
        *out = new FormatEnumerator({{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
                                     {PreferredDropEffectFormat(), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}});
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    static HRESULT FillMedium(STGMEDIUM* medium, const void* data, std::size_t bytes) {
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!memory) return E_OUTOFMEMORY;
        void* block = GlobalLock(memory);
        if (!block) {
            GlobalFree(memory);
            return E_OUTOFMEMORY;
        }
        std::memcpy(block, data, bytes);
        GlobalUnlock(memory);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return S_OK;
    }
    std::atomic<ULONG> references_{1};
    std::vector<std::wstring> paths_;
};

class ShelfDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDropSource) return E_NOINTERFACE;
        *out = static_cast<IDropSource*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape) return DRAGDROP_S_CANCEL;
        return (keys & MK_LBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    std::atomic<ULONG> references_{1};
};

// Blocking OLE drag of `paths` out of the shelf; returns the effect the
// target performed (DROPEFFECT_NONE when cancelled or refused).
DWORD DragPathsOut(HWND source, const std::vector<std::wstring>& paths) {
    if (paths.empty()) return DROPEFFECT_NONE;
    const HRESULT ole = OleInitialize(nullptr);
    if (FAILED(ole) && ole != RPC_E_CHANGED_MODE) return DROPEFFECT_NONE;
    struct OleLease {
        HRESULT result;
        ~OleLease() {
            if (SUCCEEDED(result)) OleUninitialize();
        }
    } lease{ole};
    auto* data = new HDropDataObject(paths);
    auto* dropSource = new ShelfDropSource();
    DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
    const HRESULT dropped = DoDragDrop(data, dropSource, effect, &effect);
    data->Release();
    dropSource->Release();
    (void)source;
    return dropped == DRAGDROP_S_DROP ? effect : DROPEFFECT_NONE;
}

}  // namespace

struct FileShelfWindow::Impl {
    HINSTANCE instance;
    std::string preferencesPath;
    file_shelf::Shelf shelf;
    HWND hwnd = nullptr;
    OrganizerDropTarget dropTarget;
    UINT dpi = 96;
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontSmall = nullptr;
    bool expanded = false;
    bool pinned = false;
    bool dragHover = false;
    bool menuOpen = false;
    bool draggingOut = false;
    bool mouseInside = false;
    bool loaded = false;
    int scroll = 0;
    int hoverRow = -1;
    int downRow = -1;
    POINT downPoint{};
    std::set<std::size_t> selected;

    Impl(HINSTANCE value, std::string path) : instance(value), preferencesPath(std::move(path)) {}
    ~Impl() { DestroyFonts(); }

    int Scale(int value) const {
        return static_cast<int>(std::lround(static_cast<double>(value) * static_cast<double>(dpi) / 96.0));
    }
    int HeaderHeight() const { return Scale(46); }
    int RowHeight() const { return Scale(42); }
    std::size_t VisibleRows() const { return (std::min)(shelf.size(), kMaxVisibleRows); }

    void DestroyFonts() {
        for (HFONT* slot : {&font, &fontBold, &fontSmall}) {
            if (*slot) DeleteObject(*slot);
            *slot = nullptr;
        }
    }
    void MakeFonts() {
        DestroyFonts();
        const auto make = [this](int size, int weight) {
            return CreateFontW(-Scale(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        };
        font = make(14, FW_NORMAL);
        fontBold = make(15, FW_SEMIBOLD);
        fontSmall = make(12, FW_NORMAL);
    }

    void Load() {
        loaded = true;
        if (preferencesPath.empty()) return;
        std::error_code error;
        const auto file = std::filesystem::u8path(preferencesPath);
        const auto bytes = std::filesystem::file_size(file, error);
        if (error || bytes > kMaxPreferencesBytes) return;
        std::ifstream input(file, std::ios::binary);
        if (!input) return;
        const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        // A corrupt/foreign file leaves the defaults in place rather than
        // wiping a shelf the user may still recover by hand.
        if (const auto state = file_shelf::Deserialize(text)) shelf = file_shelf::Shelf(*state);
    }
    void Save() const {
        if (preferencesPath.empty()) return;
        const auto file = std::filesystem::u8path(preferencesPath);
        std::error_code error;
        if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), error);
        const auto temporary = std::filesystem::path(file).concat(L".tmp");
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) return;
            const std::string text = file_shelf::Serialize(shelf.state());
            output.write(text.data(), static_cast<std::streamsize>(text.size()));
            output.flush();
            if (!output) return;
        }
        MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
    void RefreshExists() { shelf.RefreshExists(PathExists); }

    SIZE WindowSize() const {
        if (!shelf.enabled()) return {Scale(7), Scale(96)};
        if (!expanded) return {Scale(16), Scale(132)};
        const int rows = shelf.empty() ? Scale(58)
                                       : static_cast<int>(VisibleRows()) * RowHeight() + Scale(10);
        return {Scale(302), HeaderHeight() + rows};
    }
    void Relayout() {
        if (!hwnd) return;
        scroll = std::clamp(scroll, 0,
                            static_cast<int>(shelf.size()) - static_cast<int>(VisibleRows()) > 0
                                ? static_cast<int>(shelf.size()) - static_cast<int>(VisibleRows())
                                : 0);
        RECT work{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
            work = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
        const SIZE size = WindowSize();
        const int x = static_cast<int>(work.right) - size.cx;
        int y = static_cast<int>(work.top) +
                (static_cast<int>(work.bottom - work.top) - size.cy) / 3;
        y = std::clamp(y, static_cast<int>(work.top),
                       (std::max)(static_cast<int>(work.top), static_cast<int>(work.bottom) - static_cast<int>(size.cy)));
        SetWindowPos(hwnd, HWND_TOPMOST, x, y, size.cx, size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        const int radius = Scale(expanded ? 14 : 8);
        SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, size.cx + 1, size.cy + 1, radius * 2, radius * 2), TRUE);
        SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(shelf.enabled() ? 240 : 150), LWA_ALPHA);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void Expand() {
        if (!shelf.enabled()) return;
        if (hwnd) KillTimer(hwnd, kCollapseTimer);
        if (!expanded) {
            expanded = true;
            RefreshExists();
        }
        Relayout();
    }
    void Collapse() {
        if (!expanded) return;
        expanded = false;
        pinned = false;
        hoverRow = -1;
        Relayout();
    }
    void ScheduleCollapse() {
        if (!hwnd || !expanded || pinned || dragHover || menuOpen || draggingOut || mouseInside) return;
        SetTimer(hwnd, kCollapseTimer, 650, nullptr);
    }

    // Header button rectangles, right to left: close, pin, clear.
    RECT CloseRect(int width) const { return {width - Scale(38), Scale(7), width - Scale(6), Scale(39)}; }
    RECT PinRect(int width) const { return {width - Scale(88), Scale(7), width - Scale(40), Scale(39)}; }
    RECT ClearRect(int width) const { return {width - Scale(138), Scale(7), width - Scale(90), Scale(39)}; }
    RECT RemoveRect(int width, int row) const {
        const int top = HeaderHeight() + row * RowHeight();
        return {width - Scale(36), top + Scale(7), width - Scale(6), top + RowHeight() - Scale(7)};
    }
    int RowAt(POINT point) const {
        if (!expanded || point.y < HeaderHeight()) return -1;
        const int row = static_cast<int>((point.y - HeaderHeight()) / RowHeight());
        const std::size_t index = static_cast<std::size_t>(scroll + row);
        return row >= 0 && index < shelf.size() && row < static_cast<int>(VisibleRows())
                   ? static_cast<int>(index)
                   : -1;
    }
    static bool Inside(const RECT& rect, POINT point) { return PtInRect(&rect, point) != FALSE; }

    void AfterChange() {
        selected.clear();
        Save();
        Relayout();
    }
    void RemoveAt(std::size_t index) {
        if (shelf.RemoveAt(index)) AfterChange();
    }
    void ClearAll() {
        if (shelf.Clear()) AfterChange();
    }
    void PruneMissing() {
        RefreshExists();
        if (shelf.PruneMissing()) AfterChange();
        else Relayout();
    }
    void SetEnabled(bool enabled) {
        // Never save over a persisted shelf that was not loaded yet.
        if (!loaded) {
            Load();
            RefreshExists();
        }
        if (!shelf.SetEnabled(enabled)) return;
        Save();
        if (!enabled) {
            expanded = false;
            pinned = false;
            dragHover = false;
        }
        Relayout();
    }

    void DrawIconFor(HDC dc, const file_shelf::Item& item, int x, int y, int size) const {
        const std::wstring wide = text::Wide(item.path);
        SHFILEINFOW info{};
        UINT flags = SHGFI_ICON | SHGFI_SMALLICON;
        DWORD attributes = 0;
        if (!item.exists) {
            flags |= SHGFI_USEFILEATTRIBUTES;
            attributes = FILE_ATTRIBUTE_NORMAL;
        }
        if (SHGetFileInfoW(wide.c_str(), attributes, &info, sizeof(info), flags) && info.hIcon) {
            DrawIconEx(dc, x, y, info.hIcon, size, size, 0, nullptr, DI_NORMAL);
            DestroyIcon(info.hIcon);
        }
    }

    void Paint(HDC target) {
        RECT client{};
        GetClientRect(hwnd, &client);
        const int width = static_cast<int>(client.right);
        const int height = static_cast<int>(client.bottom);
        HDC dc = CreateCompatibleDC(target);
        HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
        if (!dc || !bitmap) {
            if (bitmap) DeleteObject(bitmap);
            if (dc) DeleteDC(dc);
            return;
        }
        const HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
        const auto fill = [dc](RECT rect, COLORREF color) {
            const HBRUSH brush = CreateSolidBrush(color);
            FillRect(dc, &rect, brush);
            DeleteObject(brush);
        };
        fill(client, RGB(23, 25, 33));
        SetBkMode(dc, TRANSPARENT);
        // Border, brighter while a drag hovers so the drop zone reads clearly.
        {
            const HPEN pen = CreatePen(PS_SOLID, Scale(1),
                                       dragHover ? RGB(122, 172, 255) : RGB(84, 94, 124));
            const HGDIOBJ oldPen = SelectObject(dc, pen);
            const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            RoundRect(dc, 0, 0, width, height, Scale(expanded ? 28 : 16), Scale(expanded ? 28 : 16));
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(pen);
        }
        const auto textOut = [dc](HFONT font, COLORREF color, RECT rect, const std::wstring& value,
                                  UINT format) {
            SelectObject(dc, font);
            SetTextColor(dc, color);
            DrawTextW(dc, value.c_str(), static_cast<int>(value.size()), &rect, format);
        };

        if (!shelf.enabled()) {
            RECT dot{width / 2 - Scale(2), height / 2 - Scale(2), width / 2 + Scale(2),
                     height / 2 + Scale(2)};
            fill(dot, RGB(120, 128, 148));
        } else if (!expanded) {
            // Grip dots plus a count badge; amber when something went missing.
            for (int i = -1; i <= 1; ++i) {
                RECT dot{width / 2 - Scale(2), height / 2 + i * Scale(12) - Scale(2),
                         width / 2 + Scale(2), height / 2 + i * Scale(12) + Scale(2)};
                fill(dot, RGB(168, 178, 205));
            }
            if (!shelf.empty()) {
                const bool anyMissing = std::any_of(shelf.state().items.begin(), shelf.state().items.end(),
                                                    [](const file_shelf::Item& item) { return !item.exists; });
                RECT badge{Scale(1), Scale(6), width - Scale(1), Scale(6) + Scale(18)};
                const HBRUSH brush = CreateSolidBrush(anyMissing ? RGB(214, 154, 52) : RGB(74, 122, 214));
                const HGDIOBJ oldBrush = SelectObject(dc, brush);
                const HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
                Ellipse(dc, badge.left, badge.top, badge.right, badge.bottom);
                SelectObject(dc, oldPen);
                SelectObject(dc, oldBrush);
                DeleteObject(brush);
                textOut(fontSmall, RGB(255, 255, 255), badge, std::to_wstring(shelf.size()),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        } else {
            RECT title{Scale(14), 0, ClearRect(width).left - Scale(4), HeaderHeight()};
            textOut(fontBold, RGB(240, 243, 250), title,
                    L"文件暂存架" + (shelf.empty() ? std::wstring()
                                                  : L" · " + std::to_wstring(shelf.size())),
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            const auto button = [&](RECT rect, const std::wstring& label, bool active) {
                textOut(fontSmall, active ? RGB(140, 184, 255) : RGB(168, 178, 205), rect, label,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            };
            if (!shelf.empty()) button(ClearRect(width), L"清空", false);
            button(PinRect(width), pinned ? L"已固定" : L"固定", pinned);
            button(CloseRect(width), L"×", false);

            if (shelf.empty()) {
                RECT hint{Scale(14), HeaderHeight(), width - Scale(14), height};
                textOut(font, RGB(168, 178, 205), hint, L"把文件拖到这里暂存\n再拖出到文件夹即可取走",
                        DT_LEFT | DT_VCENTER | DT_WORDBREAK);
            }
            for (std::size_t visible = 0; visible < VisibleRows(); ++visible) {
                const std::size_t index = static_cast<std::size_t>(scroll) + visible;
                const file_shelf::Item& item = shelf.state().items[index];
                const int top = HeaderHeight() + static_cast<int>(visible) * RowHeight();
                RECT row{Scale(6), top, width - Scale(6), top + RowHeight()};
                if (selected.count(index)) fill(row, RGB(44, 58, 92));
                else if (static_cast<int>(index) == hoverRow) fill(row, RGB(34, 38, 52));
                const int iconSize = Scale(22);
                DrawIconFor(dc, item, Scale(14), top + (RowHeight() - iconSize) / 2, iconSize);
                RECT name{Scale(46), top, width - Scale(78), top + RowHeight()};
                std::wstring label = text::Wide(file_shelf::DisplayName(item.path));
                if (label.empty()) label = text::Wide(item.path);
                textOut(font, item.exists ? RGB(232, 236, 246) : RGB(128, 134, 150), name, label,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                if (!item.exists) {
                    RECT mark{width - Scale(76), top, width - Scale(38), top + RowHeight()};
                    textOut(fontSmall, RGB(214, 154, 52), mark, L"已失效",
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                }
                textOut(font, RGB(150, 158, 180), RemoveRect(width, static_cast<int>(visible)), L"×",
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            if (shelf.size() > VisibleRows()) {
                const int trackTop = HeaderHeight();
                const int trackHeight = static_cast<int>(VisibleRows()) * RowHeight();
                const int thumbHeight = (std::max)(Scale(24), trackHeight * static_cast<int>(VisibleRows()) /
                                                                static_cast<int>(shelf.size()));
                const int maxScroll = static_cast<int>(shelf.size() - VisibleRows());
                const int thumbTop = trackTop + (maxScroll ? (trackHeight - thumbHeight) * scroll / maxScroll : 0);
                fill({width - Scale(4), thumbTop, width - Scale(2), thumbTop + thumbHeight},
                     RGB(96, 106, 134));
            }
        }
        BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }

    void ShowMenu(POINT screen) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const UINT enabledFlag = MF_STRING | (shelf.enabled() ? MF_CHECKED : MF_UNCHECKED);
        AppendMenuW(menu, enabledFlag, kMenuToggleEnabled, L"启用暂存架");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (shelf.empty() ? MF_GRAYED : MF_ENABLED), kMenuClear, L"清空暂存");
        const bool anyMissing = std::any_of(shelf.state().items.begin(), shelf.state().items.end(),
                                            [](const file_shelf::Item& item) { return !item.exists; });
        AppendMenuW(menu, MF_STRING | (anyMissing ? MF_ENABLED : MF_GRAYED), kMenuPrune, L"清除失效项");
        if (expanded) AppendMenuW(menu, MF_STRING, kMenuCollapse, L"收起");
        menuOpen = true;
        SetForegroundWindow(hwnd);
        const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0,
                                           hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
        menuOpen = false;
        switch (command) {
            case kMenuToggleEnabled: SetEnabled(!shelf.enabled()); break;
            case kMenuClear: ClearAll(); break;
            case kMenuPrune: PruneMissing(); break;
            case kMenuCollapse: pinned = false; Collapse(); break;
            default: break;
        }
        ScheduleCollapse();
    }

    void StartDragOut() {
        std::vector<std::size_t> indices(selected.begin(), selected.end());
        if (downRow >= 0 && !selected.count(static_cast<std::size_t>(downRow)))
            indices = {static_cast<std::size_t>(downRow)};
        const std::vector<std::string> paths = shelf.DragPaths(indices);
        if (paths.empty()) return;
        std::vector<std::wstring> wide;
        for (const std::string& path : paths) {
            if (std::wstring value = text::Wide(path); !value.empty()) wide.push_back(std::move(value));
        }
        if (wide.empty()) return;
        draggingOut = true;
        ReleaseCapture();
        const DWORD effect = DragPathsOut(hwnd, wide);
        draggingOut = false;
        downRow = -1;
        if (effect == DROPEFFECT_MOVE) {
            // The target moved the files; the shelf references are spent.
            bool changed = false;
            for (const std::string& path : paths) changed = shelf.Remove(path) || changed;
            if (changed) AfterChange();
        } else {
            RefreshExists();
            Relayout();
        }
        POINT cursor{};
        RECT bounds{};
        mouseInside = GetCursorPos(&cursor) && GetWindowRect(hwnd, &bounds) &&
                      PtInRect(&bounds, cursor) != FALSE;
        ScheduleCollapse();
    }

    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
            case WM_PAINT: {
                PAINTSTRUCT paint{};
                if (const HDC dc = BeginPaint(hwnd, &paint)) {
                    Paint(dc);
                    EndPaint(hwnd, &paint);
                }
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_MOUSEMOVE: {
                const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                if (!mouseInside) {
                    mouseInside = true;
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&track);
                    if (!expanded && shelf.enabled()) Expand();
                }
                if (downRow >= 0 && !draggingOut && (wParam & MK_LBUTTON)) {
                    const int dx = point.x - downPoint.x;
                    const int dy = point.y - downPoint.y;
                    const int threshold = Scale(5);
                    if (dx * dx + dy * dy >= threshold * threshold) StartDragOut();
                    return 0;
                }
                const int row = RowAt(point);
                if (row != hoverRow) {
                    hoverRow = row;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                mouseInside = false;
                hoverRow = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
                ScheduleCollapse();
                return 0;
            case WM_MOUSEWHEEL: {
                if (!expanded) return 0;
                const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                const int maxScroll = static_cast<int>(shelf.size()) > static_cast<int>(VisibleRows())
                                          ? static_cast<int>(shelf.size() - VisibleRows())
                                          : 0;
                scroll = std::clamp(scroll + (delta < 0 ? 1 : -1), 0, maxScroll);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_LBUTTONDOWN: {
                const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                downPoint = point;
                downRow = -1;
                if (!shelf.enabled()) return 0;
                if (!expanded) {
                    Expand();
                    pinned = true;
                    Relayout();
                    return 0;
                }
                RECT client{};
                GetClientRect(hwnd, &client);
                const int width = static_cast<int>(client.right);
                if (Inside(CloseRect(width), point)) {
                    pinned = false;
                    Collapse();
                    return 0;
                }
                if (Inside(PinRect(width), point)) {
                    pinned = !pinned;
                    Relayout();
                    ScheduleCollapse();
                    return 0;
                }
                if (!shelf.empty() && Inside(ClearRect(width), point)) {
                    ClearAll();
                    return 0;
                }
                const int row = RowAt(point);
                if (row >= 0) {
                    const int visible = row - scroll;
                    if (Inside(RemoveRect(width, visible), point)) {
                        RemoveAt(static_cast<std::size_t>(row));
                        return 0;
                    }
                    downRow = row;
                    if (wParam & MK_CONTROL) {
                        const auto index = static_cast<std::size_t>(row);
                        if (!selected.erase(index)) selected.insert(index);
                    } else if (!selected.count(static_cast<std::size_t>(row))) {
                        selected = {static_cast<std::size_t>(row)};
                    }
                    SetCapture(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_LBUTTONUP:
                downRow = -1;
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            case WM_RBUTTONUP: {
                POINT screen{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(hwnd, &screen);
                RefreshExists();
                ShowMenu(screen);
                return 0;
            }
            case WM_TIMER:
                if (wParam == kCollapseTimer) {
                    KillTimer(hwnd, kCollapseTimer);
                    if (!pinned && !dragHover && !menuOpen && !draggingOut && !mouseInside) Collapse();
                }
                return 0;
            case WM_DISPLAYCHANGE:
            case WM_SETTINGCHANGE:
                Relayout();
                return 0;
            case WM_DPICHANGED: {
                dpi = HIWORD(wParam) ? HIWORD(wParam) : dpi;
                MakeFonts();
                Relayout();
                return 0;
            }
            case WM_DESTROY:
                dropTarget.Detach();
                return 0;
            default:
                return DefWindowProcW(hwnd, message, wParam, lParam);
        }
    }

    static LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        Impl* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            if (self) self->hwnd = window;
        }
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        LRESULT result = 0;
        try {
            result = self->HandleMessage(message, wParam, lParam);
        } catch (...) {
            result = DefWindowProcW(window, message, wParam, lParam);
        }
        if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
        }
        return result;
    }

    bool Restore() {
        if (hwnd) return true;
        if (preferencesPath.empty()) return false;
        Load();
        RefreshExists();
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = &Impl::WndProc;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kClassName;
        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        const SIZE size = WindowSize();
        HWND created = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                                       kClassName, L"文件暂存架", WS_POPUP, 0, 0, size.cx, size.cy, nullptr,
                                       nullptr, instance, this);
        if (!created) return false;
        hwnd = created;
        dpi = GetDpiForWindow(hwnd);
        if (!dpi) dpi = 96;
        MakeFonts();
        // OLE drop-in: CF_HDROP and Shell ID lists, bounded parsing shared
        // with the organizer. Enter/Over expands the shelf under the drag;
        // Leave lets it fold away again.
        dropTarget.Attach(
            hwnd,
            [this](const OrganizerDropFeedback& feedback) {
                if (feedback.phase == OrganizerDropFeedback::Phase::Leave) {
                    dragHover = false;
                    ScheduleCollapse();
                } else if (feedback.supported && shelf.enabled()) {
                    dragHover = true;
                    Expand();
                }
            },
            [this](const std::vector<std::string>& paths, POINT) {
                if (!shelf.enabled() || paths.empty()) return false;
                dragHover = false;
                if (shelf.Add(paths, PathExists)) Save();
                selected.clear();
                expanded = true;
                // An OLE drag sends no WM_MOUSEMOVE, so arm leave tracking
                // here or the expanded shelf would never fold away.
                mouseInside = true;
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                Relayout();
                return true;
            });
        Relayout();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        return true;
    }
    void Shutdown() {
        expanded = false;
        pinned = false;
        dragHover = false;
        mouseInside = false;
        dropTarget.Detach();
        if (hwnd) {
            const HWND window = hwnd;
            hwnd = nullptr;
            DestroyWindow(window);
        }
    }
};

FileShelfWindow::FileShelfWindow(HINSTANCE instance, std::string preferencesPath)
    : impl_(std::make_unique<Impl>(instance, std::move(preferencesPath))) {}
FileShelfWindow::~FileShelfWindow() { Shutdown(); }
bool FileShelfWindow::Restore() { return impl_->Restore(); }
void FileShelfWindow::Shutdown() { impl_->Shutdown(); }
bool FileShelfWindow::Running() const { return impl_->hwnd != nullptr; }
HWND FileShelfWindow::Handle() const { return impl_->hwnd; }
bool FileShelfWindow::Enabled() const { return impl_->shelf.enabled(); }
void FileShelfWindow::SetEnabled(bool enabled) { impl_->SetEnabled(enabled); }

}  // namespace lume::platform::windows
