#include "platform/windows/dynamic_island/wechat_session_parse.h"
#include <cstdio>

namespace {
int failures = 0;
void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}
using namespace lume::platform::windows::wechat_session;
Row MakeRow(const wchar_t* chat, const wchar_t* summary, int unread, bool muted = false) {
    Row row;
    row.chat = chat;
    row.summary = summary;
    row.unread = unread;
    row.muted = muted;
    return row;
}
}  // namespace

int main() {
    const auto group = ParseSessionName(L"达拉崩吧小队\n[3条] 维达-俊彦: 好\n10:21");
    Check("group unread and summary", group && group->chat == L"达拉崩吧小队" && group->unread == 3 &&
                                      group->summary == L"维达-俊彦: 好" && group->time == L"10:21" && !group->muted);
    const auto muted = ParseSessionName(L"运营闲聊群\n[2条] 旁边的矮胖子是谁\n消息免打扰");
    Check("muted chat", muted && muted->unread == 2 && muted->muted);
    const auto read = ParseSessionName(L"曹颖✖得宝\n[图片]\n昨天");
    Check("read chat keeps bracket summary", read && read->unread == 0 && read->summary == L"[图片]");
    const auto pinned = ParseSessionName(L"百人群\n[99+条] 张三: 在吗\n星期三");
    Check("99+ unread", pinned && pinned->unread == 99 && pinned->summary == L"张三: 在吗");
    const auto collapsed = ParseSessionName(L"折叠的群聊\n[5条] x");
    Check("collapsed row", collapsed && collapsed->collapsed && collapsed->unread == 5);
    const auto official = ParseSessionName(L"公众号\n[5条] IT之家: 新闻");
    Check("official row", official && official->official && official->unread == 5);
    Check("empty name rejected", !ParseSessionName(L"").has_value());
    Check("time lines", IsTimeLine(L"昨天") && IsTimeLine(L"下午3:05") == false && IsTimeLine(L"下午03:05") &&
                        IsTimeLine(L"星期三") && !IsTimeLine(L"你好"));

    Tracker tracker;
    Check("baseline emits nothing",
          tracker.Observe({{7, MakeRow(L"A", L"hi", 2)}}, 0).empty());
    auto risen = tracker.Observe({{7, MakeRow(L"A", L"new message", 3)}}, 1000);
    Check("unread rise emits", risen.size() == 1 && risen[0].row.chat == L"A" &&
                               risen[0].row.summary == L"new message" && risen[0].pid == 7);
    Check("same summary deduped in window",
          tracker.Observe({{7, MakeRow(L"A", L"new message", 4)}}, 2000).empty());
    Check("read then no emit",
          tracker.Observe({{7, MakeRow(L"A", L"new message", 0)}}, 3000).empty());
    auto again = tracker.Observe({{7, MakeRow(L"A", L"another", 1)}}, 20000);
    Check("new message after dedup window", again.size() == 1);
    Check("muted stays silent",
          tracker.Observe({{7, MakeRow(L"M", L"quiet", 1, true)}}, 21000).empty() &&
          tracker.Observe({{7, MakeRow(L"M", L"quiet2", 2, true)}}, 22000).empty());
    auto atMe = tracker.Observe({{7, MakeRow(L"M", L"[有人@我] 看下", 3, true)}}, 23000);
    Check("muted @me breaks through", atMe.size() == 1);
    Check("visible suppression still updates state",
          tracker.Observe({{7, MakeRow(L"B", L"seen", 1)}}, 24000, false).empty() &&
          tracker.Observe({{7, MakeRow(L"B", L"seen", 1)}}, 25000).empty());
    std::printf(failures ? "%d failures\n" : "all wechat session parse checks passed\n", failures);
    return failures ? 1 : 0;
}
