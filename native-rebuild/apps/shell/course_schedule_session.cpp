#include "apps/shell/course_schedule_session.h"
#include "apps/shell/widget_shell.h"
#include "core/course_schedule/course_schedule_codec.h"
#include "platform/windows/course_schedule/course_schedule_view.h"
#include "vendor/nlohmann/json.hpp"
#include <set>
#include <utility>
namespace lume::shell {
using namespace platform::windows;
namespace {
constexpr UINT_PTR kTick = 0x7103;
struct Now { int day; int minute; };
Now LocalNow() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    // Days since 1970-01-01 via FILETIME (100ns ticks since 1601-01-01).
    FILETIME file{};
    SystemTimeToFileTime(&now, &file);
    const std::uint64_t ticks = (static_cast<std::uint64_t>(file.dwHighDateTime) << 32) |
                                file.dwLowDateTime;
    constexpr std::uint64_t kEpochTicks = 116444736000000000ULL;
    constexpr std::uint64_t kDayTicks = 864000000000ULL;
    const int day = ticks >= kEpochTicks
                        ? static_cast<int>((ticks - kEpochTicks) / kDayTicks)
                        : 0;
    return {day, now.wHour * 60 + now.wMinute};
}
course_schedule::Schedule Load(settings::IFileStore& files, const std::string& path) {
    std::string text;
    if (path.empty() || !files.ReadBounded(path, course_schedule::kMaxJsonBytes, text))
        return {};
    if (const auto decoded = course_schedule::Decode(text)) return *decoded;
    return {};
}
bool Save(settings::IFileStore& files, const std::string& path,
          const course_schedule::Schedule& schedule) {
    if (path.empty()) return true;
    const auto pending = path + ".tmp";
    if (files.Write(pending, course_schedule::Encode(schedule, true)) &&
        files.Rename(pending, path))
        return true;
    files.Remove(pending);
    return false;
}
std::wstring Wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(std::max(0, size)), L'\0');
    if (size > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            wide.data(), size);
    return wide;
}
}  // namespace

struct CourseScheduleSession::Impl {
    Impl(HINSTANCE instance, std::string path, Notify notify, std::function<void()> settings,
         settings::IFileStore* files)
        : shell(instance, std::move(path), std::move(notify), std::move(settings), files, Ports()),
          filePath(shell.Path().empty() ? std::string{} : shell.Path() + ".courses"),
          schedule(Load(shell.Files(), filePath)) {}
    WidgetShellPorts Ports() {
        WidgetShellPorts ports;
        ports.type = "courseSchedule";
        ports.windowTitle = L"HaloDesk 课程表";
        ports.enable = ui::PageCommand::CourseScheduleEnable;
        ports.disable = ui::PageCommand::CourseScheduleDisable;
        ports.liquid = ui::PageCommand::CourseScheduleLiquidGlass;
        ports.frosted = ui::PageCommand::CourseScheduleFrostedGlass;
        ports.none = ui::PageCommand::CourseScheduleMaterialNone;
        ports.acrylic = ui::PageCommand::CourseScheduleAcrylic;
        ports.reset = ui::PageCommand::CourseScheduleReset;
        ports.scaleFirst = ui::PageCommand::CourseScheduleScaleFirst;
        ports.scaleLast = ui::PageCommand::CourseScheduleScaleLast;
        ports.draw = [this](WidgetCanvas& canvas, float w, float h) {
            const auto now = LocalNow();
            shownMinute = now.day * 1440 + now.minute;
            CourseScheduleReading reading;
            reading.today = course_schedule::CoursesOnDay(schedule, now.day);
            reading.week = course_schedule::WeekOfDay(schedule, now.day);
            reading.beforeSemester = schedule.semesterStartDay > 0 && reading.week < 1;
            reading.hasCourses = !schedule.courses.empty();
            if (const auto next = course_schedule::FindNext(schedule, now.day, now.minute);
                next && next->daysAhead == 0) {
                reading.nextId = next->course.id;
                reading.nextInProgress = next->inProgress;
            }
            DrawCourseSchedule(canvas, w, h, reading,
                               course_schedule::WeekdayOfDay(now.day), now.minute);
        };
        ports.event = [this](HWND, UINT message, WPARAM w, LPARAM) -> std::optional<LRESULT> {
            if (message == WM_TIMER && w != kTick) return {};
            if (message == WM_TIMER || message == WM_TIMECHANGE ||
                message == WM_POWERBROADCAST) {
                Tick();
                return message == WM_TIMER ? std::optional<LRESULT>{0} : std::nullopt;
            }
            return {};
        };
        ports.running = [this](bool on) {
            if (const HWND hwnd = shell.Handle()) {
                if (on) { SetTimer(hwnd, kTick, 30000, nullptr); Tick(); }
                else KillTimer(hwnd, kTick);
            }
        };
        ports.extra = [this] { return Extra(); };
        // Restore defaults keeps the courses: they are the user's data, not
        // appearance. Only the reminder lead returns to 15 minutes.
        ports.resetOwn = [this] {
            auto next = schedule;
            next.remindMinutes = 15;
            const bool saved = Store(next);
            shell.Paint();
            return saved;
        };
        return ports;
    }
    std::wstring Extra() const {
        auto json = nlohmann::json::parse(course_schedule::Encode(schedule), nullptr, false);
        if (!json.is_object()) return {};
        json.erase("version");
        const auto body = json.dump();
        return L"," + Wide(body.substr(1, body.size() - 2));
    }
    bool Store(const course_schedule::Schedule& next) {
        if (!course_schedule::Valid(next) || !Save(shell.Files(), filePath, next)) {
            shell.SetError(L"save");
            return false;
        }
        schedule = next;
        shell.SetError({});
        return true;
    }
    void Tick() {
        const auto now = LocalNow();
        if (now.day * 1440 + now.minute != shownMinute) shell.Paint();
        if (!reminder || !course_schedule::ReminderDue(schedule, now.day, now.minute)) return;
        const auto next = course_schedule::FindNext(schedule, now.day, now.minute);
        if (!next) return;
        const auto key = std::to_string(now.day) + "|" + next->course.id;
        // Keep only today's keys; yesterday's reminders never refire.
        for (auto it = reminded.begin(); it != reminded.end();)
            it = it->rfind(std::to_string(now.day) + "|", 0) == 0 ? std::next(it)
                                                                  : reminded.erase(it);
        if (reminded.insert(key).second) reminder(next->course, next->minutesUntil);
    }
    std::optional<std::wstring> HandlePage(ui::PageCommand command) {
        using C = ui::PageCommand;
        if (shell.Busy()) return {};
        const auto in = [&](C first, C last) { return command >= first && command <= last; };
        const auto offset = [&](C first) {
            return static_cast<int>(command) - static_cast<int>(first);
        };
        auto next = schedule;
        if (command == C::CourseScheduleRemindOn || command == C::CourseScheduleRemindOff)
            next.remindEnabled = command == C::CourseScheduleRemindOn;
        else if (in(C::CourseScheduleRemindMinutesFirst, C::CourseScheduleRemindMinutesLast))
            next.remindMinutes = offset(C::CourseScheduleRemindMinutesFirst) + 1;
        else if (in(C::CourseScheduleSemesterStartFirst, C::CourseScheduleSemesterStartLast))
            next.semesterStartDay = offset(C::CourseScheduleSemesterStartFirst);
        else if (in(C::CourseScheduleRemoveFirst, C::CourseScheduleRemoveLast)) {
            const std::size_t index =
                static_cast<std::size_t>(offset(C::CourseScheduleRemoveFirst));
            if (index >= next.courses.size()) return shell.State(true, false);
            next.courses.erase(next.courses.begin() + static_cast<std::ptrdiff_t>(index));
        } else if (command == C::CourseScheduleClear)
            next.courses.clear();
        else
            return shell.HandlePage(command);
        const bool saved = Store(next);
        shell.Paint();
        return shell.State(true, saved);
    }
    std::optional<std::wstring> HandlePayload(bool importSchedule, const std::string& json) {
        if (shell.Busy()) return {};
        bool saved = false;
        if (importSchedule) {
            if (const auto decoded = course_schedule::Decode(json)) saved = Store(*decoded);
        } else if (const auto course = course_schedule::DecodeCourse(json)) {
            auto next = schedule;
            if (course_schedule::Upsert(next, *course)) saved = Store(next);
        }
        if (!saved) shell.SetError(L"save");
        shell.Paint();
        return shell.State(true, saved);
    }
    WidgetShell shell;
    std::string filePath;
    course_schedule::Schedule schedule;
    Reminder reminder;
    std::set<std::string> reminded;
    int shownMinute = -1;
};

CourseScheduleSession::CourseScheduleSession(HINSTANCE instance, std::string path, Notify notify,
                                             std::function<void()> settings,
                                             settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(path), std::move(notify),
                                   std::move(settings), files)) {}
CourseScheduleSession::~CourseScheduleSession() { impl_->shell.Shutdown(); }
bool CourseScheduleSession::Restore() { return impl_->shell.Restore(); }
void CourseScheduleSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler) {
    impl_->shell.SetMaterialSelectionHandler(std::move(handler));
}
void CourseScheduleSession::SetGlassScope(uint32_t scope) { impl_->shell.SetGlassScope(scope); }
void CourseScheduleSession::SetReminderHandler(Reminder handler) {
    impl_->reminder = std::move(handler);
}
std::optional<std::wstring> CourseScheduleSession::HandlePage(ui::PageCommand command) {
    return impl_->HandlePage(command);
}
std::optional<std::wstring> CourseScheduleSession::HandlePayload(bool importSchedule,
                                                                 const std::string& json) {
    return impl_->HandlePayload(importSchedule, json);
}
std::wstring CourseScheduleSession::State() const { return impl_->shell.State(); }
void CourseScheduleSession::Shutdown() { impl_->shell.Shutdown(); }
bool CourseScheduleSession::Running() const { return impl_->shell.Running(); }
HWND CourseScheduleSession::Handle() const { return impl_->shell.Handle(); }
const widget::Preferences& CourseScheduleSession::Snapshot() const {
    return impl_->shell.Preferences();
}
const course_schedule::Schedule& CourseScheduleSession::Schedule() const {
    return impl_->schedule;
}
}  // namespace lume::shell
