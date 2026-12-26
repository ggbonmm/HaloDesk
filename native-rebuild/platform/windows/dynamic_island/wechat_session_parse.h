#pragma once
// Pure parsing of WeChat PC (4.x) conversation-list rows exposed through
// UI Automation. WeChat does not post Windows toasts, so the island reads
// the visible session list instead: each row is an mmui::ChatSessionCell
// whose Name is a multi-line string
//   <chat name>\n[<N>条] <latest message summary>\n<time>
// with a trailing 消息免打扰 line for muted chats. The row format and the
// unread-rise detection approach follow the community project
// Amo-1212/wechat-notify-pc (itself ported from atrium-desktop, MIT);
// this implementation is written from that documented format only.
// Platform-free so it can be unit-tested anywhere.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lume::platform::windows::wechat_session {

struct Row {
    std::wstring chat;
    std::wstring summary;
    std::wstring time;
    int unread = 0;
    bool muted = false;
    bool collapsed = false;  // 折叠的群聊 aggregate row
    bool official = false;   // 公众号/服务号/订阅号 aggregate row
};

inline std::wstring Trim(std::wstring_view value) {
    std::size_t begin = 0, end = value.size();
    while (begin < end && (value[begin] == L' ' || value[begin] == L'\t' || value[begin] == L'\r')) ++begin;
    while (end > begin && (value[end - 1] == L' ' || value[end - 1] == L'\t' || value[end - 1] == L'\r')) --end;
    return std::wstring(value.substr(begin, end - begin));
}

inline bool IsTimeLine(std::wstring_view value) {
    if (value == L"昨天" || value == L"前天" || value == L"刚刚") return true;
    if (value.size() >= 3 && value.substr(0, 2) == L"星期") return true;
    // HH:MM, optionally prefixed by 上午/下午/凌晨/晚上.
    for (const auto prefix : {L"上午", L"下午", L"凌晨", L"晚上"})
        if (value.size() > 2 && value.substr(0, 2) == prefix) value = value.substr(2);
    if (value.size() != 5 || value[2] != L':') return false;
    for (const auto index : {0, 1, 3, 4})
        if (value[index] < L'0' || value[index] > L'9') return false;
    return true;
}

inline std::optional<Row> ParseSessionName(std::wstring_view name) {
    std::vector<std::wstring> lines;
    std::size_t start = 0;
    while (start <= name.size()) {
        const auto newline = name.find(L'\n', start);
        lines.push_back(Trim(name.substr(start, newline == std::wstring_view::npos
                                                    ? std::wstring_view::npos : newline - start)));
        if (newline == std::wstring_view::npos) break;
        start = newline + 1;
    }
    if (lines.empty() || lines.front().empty()) return std::nullopt;
    Row row;
    row.chat = lines.front();
    row.collapsed = row.chat == L"折叠的群聊";
    row.official = row.chat == L"公众号" || row.chat == L"服务号" || row.chat == L"订阅号";
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (line.empty()) continue;
        if (line == L"消息免打扰") { row.muted = true; continue; }
        if (IsTimeLine(line)) { row.time = line; continue; }
        if (!row.summary.empty()) continue;  // keep the first summary line only
        std::wstring_view summary = line;
        // "[3条] 张三: 你好" / "[99+条] ..." carries the unread count.
        if (summary.size() > 3 && summary.front() == L'[') {
            std::size_t pos = 1;
            long count = 0;
            bool digits = false;
            while (pos < summary.size() && summary[pos] >= L'0' && summary[pos] <= L'9') {
                count = count * 10 + (summary[pos] - L'0');
                if (count > 100000) count = 100000;
                digits = true;
                ++pos;
            }
            if (digits && pos < summary.size() && summary[pos] == L'+') ++pos;
            if (digits && pos + 1 < summary.size() && summary[pos] == L'条' && summary[pos + 1] == L']') {
                row.unread = static_cast<int>(count);
                summary = summary.substr(pos + 2);
                while (!summary.empty() && summary.front() == L' ') summary.remove_prefix(1);
            }
        }
        row.summary = std::wstring(summary);
    }
    return row;
}

struct Event {
    std::uint32_t pid = 0;
    Row row;
};

// Diffs successive session-list snapshots. The first snapshot only builds a
// baseline (existing unread must not burst onto the island at startup);
// afterwards a chat emits when its unread count rises. Muted chats stay
// silent unless the summary carries WeChat's own [有人@我] marker. The same
// chat+summary is never emitted twice inside the dedup window, which is
// what keeps the UIA, toast and tray-attention channels from triple-posting.
class Tracker final {
public:
    static constexpr std::int64_t DedupWindowMs = 15000;
    std::vector<Event> Observe(const std::vector<std::pair<std::uint32_t, Row>>& rows,
                               std::int64_t nowMs, bool emit = true) {
        std::vector<Event> events;
        for (const auto& [pid, row] : rows) {
            const auto key = std::to_wstring(pid) + L"\n" + row.chat;
            auto& state = states_[key];
            const bool known = state.seen;
            const int previousUnread = state.unread;
            const std::wstring previousSummary = state.summary;
            state.seen = true;
            state.unread = row.unread;
            state.summary = row.summary;
            state.time = row.time;
            if (!baseline_ || !emit || row.collapsed || row.official) continue;
            const bool atMe = row.summary.find(L"[有人@我]") != std::wstring::npos;
            if (row.muted && !atMe) continue;
            bool fresh = known && row.unread > previousUnread;
            // Unread pinned at 99+ cannot rise; a changed summary with the
            // @-me marker is the only reliable new-message signal there.
            if (!fresh && known && atMe && row.unread > 0 && row.summary != previousSummary) fresh = true;
            if (!fresh && !known && row.unread > 0) fresh = true;  // chat scrolled into view with unread
            if (!fresh || row.summary.empty()) continue;
            if (state.lastEmitSummary == row.summary && nowMs - state.lastEmitMs < DedupWindowMs) continue;
            state.lastEmitSummary = row.summary;
            state.lastEmitMs = nowMs;
            events.push_back({pid, row});
        }
        baseline_ = true;
        return events;
    }
    void Reset() { states_.clear(); baseline_ = false; }
private:
    struct State {
        bool seen = false;
        int unread = 0;
        std::wstring summary, time, lastEmitSummary;
        std::int64_t lastEmitMs = -DedupWindowMs;
    };
    std::map<std::wstring, State> states_;
    bool baseline_ = false;
};

}  // namespace lume::platform::windows::wechat_session
