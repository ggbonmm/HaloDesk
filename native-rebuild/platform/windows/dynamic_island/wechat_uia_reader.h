#pragma once
#include "platform/windows/dynamic_island/wechat_session_parse.h"
#include <cstdint>
#include <utility>
#include <vector>

namespace lume::platform::windows {

// Reads the visible WeChat PC (4.x) conversation list through UI Automation.
// Read-only: no injection, no database or memory access, and the WeChat
// window is never woken, restored or brought to the foreground. When WeChat
// is minimized or hidden in the tray it does not build the session list, so
// this returns no rows and the caller falls back to tray-attention alerts.
struct WeChatUiaSnapshot {
    bool windowReadable = false;  // a visible WeChat main window was found
    std::vector<std::pair<std::uint32_t, wechat_session::Row>> rows;
};

WeChatUiaSnapshot ReadWeChatSessions();

}  // namespace lume::platform::windows
