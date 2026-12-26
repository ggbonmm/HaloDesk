#pragma once
#include <algorithm>
#include <optional>
#include <string>
#include <vector>

// A student's weekly course schedule: courses entered by hand, shown on the
// desktop for today, with the next class called out. Pure date/time
// arithmetic; no I/O. Days are days since 1970-01-01 (a Thursday), minutes
// are minutes since local midnight, weekdays are 1=Monday .. 7=Sunday.
namespace lume::course_schedule {

inline constexpr std::size_t kMaxCourses = 200;
inline constexpr std::size_t kTextLimit = 120;  // UTF-8 bytes per text field.
inline constexpr int kMaxWeek = 30;
inline constexpr int kLatestDay = 2932896;  // 9999-12-31.

enum class Parity { Every = 0, Odd = 1, Even = 2 };

struct Course {
    std::string id;        // [A-Za-z0-9-]{1,64}, stable across edits.
    std::string name;      // UTF-8, non-empty.
    int weekday = 1;       // 1=Monday .. 7=Sunday.
    int startMinute = 480; // 0..1439.
    int endMinute = 570;   // startMinute < endMinute <= 1440.
    std::string period;    // Optional 节次 label, e.g. "1-2节".
    std::string room;      // Optional 教室.
    std::string teacher;   // Optional 教师.
    int weekStart = 1;     // First teaching week, 1..kMaxWeek.
    int weekEnd = 16;      // Last teaching week, weekStart..kMaxWeek.
    Parity parity = Parity::Every;  // 单双周.
};

struct Schedule {
    // Monday of teaching week 1, as days since 1970-01-01; 0 = not set.
    // Without it the week is unknown: weekday filtering still applies, but
    // week ranges and 单双周 cannot, so every course that weekday shows.
    int semesterStartDay = 0;
    bool remindEnabled = true;
    int remindMinutes = 15;  // Island reminder this long before class, 1..120.
    std::vector<Course> courses;
};

inline bool ValidId(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
    }
    return true;
}
inline bool ValidCourse(const Course& course) {
    return ValidId(course.id) && !course.name.empty() &&
           course.name.size() <= kTextLimit && course.period.size() <= kTextLimit &&
           course.room.size() <= kTextLimit && course.teacher.size() <= kTextLimit &&
           course.weekday >= 1 && course.weekday <= 7 &&
           course.startMinute >= 0 && course.startMinute < course.endMinute &&
           course.endMinute <= 1440 && course.weekStart >= 1 &&
           course.weekStart <= course.weekEnd && course.weekEnd <= kMaxWeek &&
           (course.parity == Parity::Every || course.parity == Parity::Odd ||
            course.parity == Parity::Even);
}
inline bool Valid(const Schedule& schedule) {
    if (schedule.semesterStartDay < 0 || schedule.semesterStartDay > kLatestDay ||
        schedule.remindMinutes < 1 || schedule.remindMinutes > 120 ||
        schedule.courses.size() > kMaxCourses)
        return false;
    for (std::size_t i = 0; i < schedule.courses.size(); ++i) {
        if (!ValidCourse(schedule.courses[i])) return false;
        for (std::size_t j = i + 1; j < schedule.courses.size(); ++j)
            if (schedule.courses[i].id == schedule.courses[j].id) return false;
    }
    return true;
}

// 1=Monday .. 7=Sunday for a day count. 1970-01-01 (day 0) was a Thursday.
constexpr int WeekdayOfDay(int day) {
    const int shifted = (day + 3) % 7;
    return (shifted < 0 ? shifted + 7 : shifted) + 1;
}

// Teaching week containing `day`: 1-based, <=0 before the semester starts,
// 0 when the semester start is unset (week unknown).
inline int WeekOfDay(const Schedule& schedule, int day) {
    if (schedule.semesterStartDay <= 0) return 0;
    const int offset = day - schedule.semesterStartDay;
    // Floor division so the days before week 1 land in week 0 or earlier.
    return (offset >= 0 ? offset / 7 : -((-offset + 6) / 7)) + 1;
}

inline bool RunsInWeek(const Course& course, int week) {
    if (week == 0) return true;  // Unknown week: ranges/parity cannot apply.
    if (week < course.weekStart || week > course.weekEnd) return false;
    if (course.parity == Parity::Odd) return week % 2 == 1;
    if (course.parity == Parity::Even) return week % 2 == 0;
    return true;
}

// The courses of one day, earliest first (ties keep entry order).
inline std::vector<Course> CoursesOnDay(const Schedule& schedule, int day) {
    const int weekday = WeekdayOfDay(day);
    const int week = WeekOfDay(schedule, day);
    std::vector<Course> result;
    if (schedule.semesterStartDay > 0 && week < 1) return result;
    for (const auto& course : schedule.courses)
        if (course.weekday == weekday && RunsInWeek(course, week))
            result.push_back(course);
    std::stable_sort(result.begin(), result.end(), [](const Course& a, const Course& b) {
        return a.startMinute < b.startMinute;
    });
    return result;
}

struct NextCourse {
    Course course;
    int day = 0;           // Day count of the occurrence.
    int daysAhead = 0;     // 0 = today.
    int minutesUntil = 0;  // From now until it starts; negative if in class.
    bool inProgress = false;
};

// The course in progress now, else the next one to start. Searches 15 days
// ahead: a weekly course with 单双周 repeats at most every 14 days, so a
// course that will run again within its week range is always found unless
// the semester ends first. A course that already ended today is skipped.
inline std::optional<NextCourse> FindNext(const Schedule& schedule, int day, int minuteOfDay) {
    for (int ahead = 0; ahead <= 14; ++ahead) {
        for (const auto& course : CoursesOnDay(schedule, day + ahead)) {
            if (ahead == 0 && minuteOfDay >= course.endMinute) continue;
            NextCourse next;
            next.course = course;
            next.day = day + ahead;
            next.daysAhead = ahead;
            next.minutesUntil = ahead * 1440 + course.startMinute - minuteOfDay;
            next.inProgress = ahead == 0 && minuteOfDay >= course.startMinute;
            return next;
        }
    }
    return std::nullopt;
}

// Whether the island reminder should fire now: enabled, the next course is
// today, starts within the lead time, and has not started yet. The caller
// dedupes per (day, course id) so it fires once.
inline bool ReminderDue(const Schedule& schedule, int day, int minuteOfDay) {
    if (!schedule.remindEnabled) return false;
    const auto next = FindNext(schedule, day, minuteOfDay);
    return next && next->daysAhead == 0 && !next->inProgress &&
           next->minutesUntil <= schedule.remindMinutes;
}

// Insert or replace by id. False when invalid or the schedule is full.
inline bool Upsert(Schedule& schedule, Course course) {
    if (!ValidCourse(course)) return false;
    for (auto& existing : schedule.courses)
        if (existing.id == course.id) { existing = std::move(course); return true; }
    if (schedule.courses.size() >= kMaxCourses) return false;
    schedule.courses.push_back(std::move(course));
    return true;
}
inline bool Remove(Schedule& schedule, const std::string& id) {
    const auto at = std::find_if(schedule.courses.begin(), schedule.courses.end(),
                                 [&](const Course& c) { return c.id == id; });
    if (at == schedule.courses.end()) return false;
    schedule.courses.erase(at);
    return true;
}

}  // namespace lume::course_schedule
