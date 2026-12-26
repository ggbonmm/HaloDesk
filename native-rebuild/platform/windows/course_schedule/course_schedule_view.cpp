#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "platform/windows/course_schedule/course_schedule_view.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <string>
namespace lume::platform::windows {
namespace {
constexpr auto kBold = static_cast<WidgetTextWeight>(700);
constexpr auto kSemi = static_cast<WidgetTextWeight>(600);
const wchar_t* const kWeekdays[] = {L"星期一", L"星期二", L"星期三", L"星期四",
                                    L"星期五", L"星期六", L"星期日"};
std::wstring Wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>((std::max)(0, size)), L'\0');
    if (size > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            wide.data(), size);
    return wide;
}
std::wstring Clock(int minute) {
    wchar_t buffer[16]{};
    swprintf_s(buffer, L"%02d:%02d", minute / 60, minute % 60);
    return buffer;
}
}  // namespace

void DrawCourseSchedule(WidgetCanvas& c, float width, float height,
                        const CourseScheduleReading& reading, int weekday, int minuteOfDay) {
    const float k = std::clamp((std::min)(width / 400, height / 190), .45f, 4.f);
    const std::uint32_t white = 0xffffff, accent = 0x64d2ff;
    const float pad = 18 * k;
    std::wstring title = L"今日课程";
    if (weekday >= 1 && weekday <= 7) title += L" · " + std::wstring(kWeekdays[weekday - 1]);
    if (reading.week > 0) title += L" · 第" + std::to_wstring(reading.week) + L"周";
    c.Text(title, {pad, 12 * k, width - 2 * pad, 22 * k}, 15 * k, white, 1, kBold);

    const auto empty = [&](const std::wstring& line, const std::wstring& hint) {
        c.Text(line, {pad, height / 2 - 24 * k, width - 2 * pad, 24 * k}, 16 * k, white, .95f,
               kSemi, WidgetTextAlign::Center);
        if (!hint.empty())
            c.Text(hint, {pad, height / 2 + 4 * k, width - 2 * pad, 20 * k}, 12 * k, white, .65f,
                   WidgetTextWeight::Normal, WidgetTextAlign::Center);
    };
    if (!reading.hasCourses) {
        empty(L"还没有录入课程", L"在设置里添加课程后，这里显示今日课表");
        return;
    }
    if (reading.beforeSemester) {
        empty(L"还没开学", L"开学后这里显示今日课程");
        return;
    }
    if (reading.today.empty()) {
        empty(L"今天没课", reading.week == 0 ? L"设置开学日期后可按周次与单双周显示" : L"");
        return;
    }
    const float top = 42 * k, rowHeight = 30 * k;
    const int rows = (std::max)(1, static_cast<int>((height - top - 8 * k) / rowHeight));
    const int count = std::min<int>(rows, static_cast<int>(reading.today.size()));
    // Keep the next course in view when the day is longer than the widget.
    int first = 0;
    for (int i = 0; i < static_cast<int>(reading.today.size()); ++i)
        if (reading.today[static_cast<std::size_t>(i)].id == reading.nextId) first = i;
    first = std::clamp(first, 0, (std::max)(0, static_cast<int>(reading.today.size()) - count));
    for (int row = 0; row < count; ++row) {
        const auto& course = reading.today[static_cast<std::size_t>(first + row)];
        const float y = top + row * rowHeight;
        const bool next = course.id == reading.nextId;
        const bool done = minuteOfDay >= course.endMinute;
        const float alpha = done ? .45f : 1.f;
        if (next)
            c.Rounded({pad - 8 * k, y - 2 * k, width - 2 * pad + 16 * k, rowHeight - 4 * k},
                      8 * k, accent, .22f);
        c.Text(Clock(course.startMinute), {pad, y, 52 * k, rowHeight}, 13 * k,
               next ? accent : white, alpha, kSemi);
        std::wstring name = Wide(course.name);
        if (next) name += reading.nextInProgress ? L" · 上课中" : L" · 下一节";
        c.Text(name, {pad + 58 * k, y, width - pad - 58 * k - 118 * k, rowHeight}, 13.5f * k,
               white, alpha, next ? kBold : WidgetTextWeight::Normal);
        std::wstring meta = Wide(course.period);
        if (!course.room.empty()) meta += (meta.empty() ? L"" : L" · ") + Wide(course.room);
        if (meta.empty()) meta = Clock(course.endMinute) + L" 下课";
        c.Text(meta, {width - pad - 116 * k, y, 116 * k, rowHeight}, 12 * k, white, .7f * alpha,
               WidgetTextWeight::Normal, WidgetTextAlign::Right);
    }
    if (static_cast<int>(reading.today.size()) > count) {
        const int hidden = static_cast<int>(reading.today.size()) - count;
        c.Text(L"还有 " + std::to_wstring(hidden) + L" 节", {pad, height - 20 * k, width - 2 * pad, 16 * k},
               11 * k, white, .6f, WidgetTextWeight::Normal, WidgetTextAlign::Right);
    }
}
}  // namespace lume::platform::windows
