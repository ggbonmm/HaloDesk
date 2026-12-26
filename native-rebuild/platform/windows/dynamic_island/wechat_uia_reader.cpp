#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "platform/windows/dynamic_island/wechat_uia_reader.h"
#include "platform/windows/dynamic_island/notification_receiver.h"
#include <windows.h>
#include <ole2.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;

std::wstring ExecutablePath(DWORD pid) {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t buffer[MAX_PATH]{};
    DWORD size = static_cast<DWORD>(std::size(buffer));
    const bool ok = QueryFullProcessImageNameW(process, 0, buffer, &size) != FALSE;
    CloseHandle(process);
    return ok ? std::wstring(buffer, size) : std::wstring{};
}

struct WindowSearch {
    std::vector<std::pair<HWND, DWORD>> windows;
};

BOOL CALLBACK CollectWeChatWindows(HWND window, LPARAM data) {
    auto& search = *reinterpret_cast<WindowSearch*>(data);
    if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
    if (GetAncestor(window, GA_ROOT) != window) return TRUE;
    wchar_t className[128]{};
    if (!GetClassNameW(window, className, static_cast<int>(std::size(className)))) return TRUE;
    // WeChat 4.x main windows are Qt QWindowIcon windows.
    if (!wcsstr(className, L"QWindowIcon")) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || !IsWeChatExecutablePath(ExecutablePath(pid))) return TRUE;
    search.windows.emplace_back(window, pid);
    return TRUE;
}

ComPtr<IUIAutomationCondition> ClassCondition(IUIAutomation* automation, const wchar_t* className) {
    VARIANT value{};
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(className);
    ComPtr<IUIAutomationCondition> condition;
    automation->CreatePropertyCondition(UIA_ClassNamePropertyId, value, &condition);
    VariantClear(&value);
    return condition;
}
}  // namespace

WeChatUiaSnapshot ReadWeChatSessions() {
    WeChatUiaSnapshot snapshot;
    WindowSearch search;
    EnumWindows(CollectWeChatWindows, reinterpret_cast<LPARAM>(&search));
    if (search.windows.empty()) return snapshot;

    ComPtr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&automation))) &&
        FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&automation))))
        return snapshot;
    // Bound a wedged UIA provider so the receiver thread never stalls.
    ComPtr<IUIAutomation2> limits;
    if (SUCCEEDED(automation.As(&limits)) && limits) {
        limits->put_ConnectionTimeout(1000);
        limits->put_TransactionTimeout(2000);
    }

    // Session-row class names across WeChat 4.x builds (documented by
    // Amo-1212/wechat-notify-pc); match any of them.
    ComPtr<IUIAutomationCondition> cells;
    for (const auto* className : {L"mmui::ChatSessionCell", L"mmui::ChatSessionCellV2",
                                  L"mmui::ChatSessionCellView", L"ChatSessionCell"}) {
        auto one = ClassCondition(automation.Get(), className);
        if (!one) continue;
        if (!cells) { cells = one; continue; }
        ComPtr<IUIAutomationCondition> combined;
        if (SUCCEEDED(automation->CreateOrCondition(cells.Get(), one.Get(), &combined)) && combined)
            cells = combined;
    }
    if (!cells) return snapshot;

    for (const auto& [window, pid] : search.windows) {
        ComPtr<IUIAutomationElement> root;
        if (FAILED(automation->ElementFromHandle(window, &root)) || !root) continue;
        ComPtr<IUIAutomationElementArray> items;
        if (FAILED(root->FindAll(TreeScope_Descendants, cells.Get(), &items)) || !items) continue;
        snapshot.windowReadable = true;
        int count = 0;
        if (FAILED(items->get_Length(&count))) continue;
        for (int i = 0; i < count && snapshot.rows.size() < 200; ++i) {
            ComPtr<IUIAutomationElement> item;
            if (FAILED(items->GetElement(i, &item)) || !item) continue;
            BSTR name = nullptr;
            if (FAILED(item->get_CurrentName(&name)) || !name) continue;
            std::wstring text(name, SysStringLen(name));
            SysFreeString(name);
            if (auto row = wechat_session::ParseSessionName(text))
                snapshot.rows.emplace_back(pid, std::move(*row));
        }
    }
    return snapshot;
}

}  // namespace lume::platform::windows
