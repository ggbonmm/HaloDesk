// Pure-logic tests for the course schedule: week/parity filtering, next
// course, reminder window and the JSON codec. No Windows dependency, so it
// also builds standalone: g++ -std=c++17 -I. tests/unit/course_schedule_test.cpp
// core/course_schedule/course_schedule_codec.cpp
#include "core/course_schedule/course_schedule.h"
#include "core/course_schedule/course_schedule_codec.h"
#include <cstdio>
#include <string>

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}
using namespace lume::course_schedule;

// 2026-09-07 is a Monday; days since 1970-01-01:
constexpr int kMonday = 20703;  // verified below via WeekdayOfDay

Course Make(std::string id, int weekday, int start, int end) {
    Course course;
    course.id = std::move(id);
    course.name = "建筑设计";
    course.weekday = weekday;
    course.startMinute = start;
    course.endMinute = end;
    return course;
}
Schedule Sample() {
    Schedule schedule;
    schedule.semesterStartDay = kMonday;  // Week 1 starts this Monday.
    schedule.courses.push_back(Make("mon-am", 1, 480, 570));       // Mon 08:00
    auto odd = Make("mon-odd", 1, 600, 690);
    odd.parity = Parity::Odd;
    schedule.courses.push_back(odd);                               // Mon 10:00, odd weeks
    auto even = Make("tue-even", 2, 480, 570);
    even.parity = Parity::Even;
    even.weekStart = 2;
    even.weekEnd = 16;
    schedule.courses.push_back(even);                              // Tue, even weeks 2-16
    auto late = Make("fri-late", 5, 840, 930);
    late.weekStart = 3;
    late.weekEnd = 4;
    schedule.courses.push_back(late);                              // Fri, weeks 3-4 only
    return schedule;
}
}  // namespace

int main() {
    Check(WeekdayOfDay(0) == 4, "1970-01-01 is Thursday");
    Check(WeekdayOfDay(kMonday) == 1, "sample Monday");
    Check(WeekdayOfDay(kMonday + 6) == 7, "sample Sunday");

    const auto schedule = Sample();
    Check(Valid(schedule), "sample valid");
    Check(WeekOfDay(schedule, kMonday) == 1, "week 1 Monday");
    Check(WeekOfDay(schedule, kMonday + 6) == 1, "week 1 Sunday");
    Check(WeekOfDay(schedule, kMonday + 7) == 2, "week 2 Monday");
    Check(WeekOfDay(schedule, kMonday - 1) == 0, "day before semester");
    Check(WeekOfDay(schedule, kMonday - 8) == -1, "week before semester");

    // Today filtering with parity and week range.
    Check(CoursesOnDay(schedule, kMonday).size() == 2, "week1 Mon: both courses");
    Check(CoursesOnDay(schedule, kMonday + 7).size() == 1, "week2 Mon: odd course off");
    Check(CoursesOnDay(schedule, kMonday + 1).empty(), "week1 Tue: even course not started");
    Check(CoursesOnDay(schedule, kMonday + 8).size() == 1, "week2 Tue: even course on");
    Check(CoursesOnDay(schedule, kMonday + 4).empty(), "week1 Fri: range not reached");
    Check(CoursesOnDay(schedule, kMonday + 18).size() == 1, "week3 Fri: in range");
    Check(CoursesOnDay(schedule, kMonday - 7).empty(), "before semester: nothing");
    const auto monday = CoursesOnDay(schedule, kMonday);
    Check(monday.size() == 2 && monday[0].id == "mon-am" && monday[1].id == "mon-odd",
          "sorted by start time");

    // Without a semester start the week is unknown: parity/range ignored.
    Schedule unset = schedule;
    unset.semesterStartDay = 0;
    Check(WeekOfDay(unset, kMonday) == 0, "unset semester: week unknown");
    Check(CoursesOnDay(unset, kMonday + 7).size() == 2, "unset semester: parity ignored");

    // Next course: before, during, after, and across days.
    auto next = FindNext(schedule, kMonday, 420);
    Check(next && next->course.id == "mon-am" && next->minutesUntil == 60 && !next->inProgress,
          "next before first class");
    next = FindNext(schedule, kMonday, 500);
    Check(next && next->course.id == "mon-am" && next->inProgress && next->minutesUntil == -20,
          "in progress");
    next = FindNext(schedule, kMonday, 570);
    Check(next && next->course.id == "mon-odd" && next->minutesUntil == 30, "between classes");
    next = FindNext(schedule, kMonday, 700);
    Check(next && next->course.id == "mon-am" && next->daysAhead == 7,
          "after Monday classes: Tue/Fri filtered out, next is week2 Mon");
    next = FindNext(schedule, kMonday + 4 * 7, 0);  // Week 5 Monday.
    Check(next && next->course.id == "mon-am", "weekly course still found in week 5");
    Schedule ended = schedule;
    for (auto& course : ended.courses) { course.weekEnd = 2; }
    Check(!FindNext(ended, kMonday + 14, 0), "semester over: no next course");
    Check(!FindNext(Schedule{}, kMonday, 0), "empty schedule: no next course");

    // Reminder window.
    Check(ReminderDue(schedule, kMonday, 465), "15 min before: due");
    Check(ReminderDue(schedule, kMonday, 479), "1 min before: due");
    Check(!ReminderDue(schedule, kMonday, 464), "16 min before: not yet");
    Check(!ReminderDue(schedule, kMonday, 480), "at start: not a reminder");
    Schedule muted = schedule;
    muted.remindEnabled = false;
    Check(!ReminderDue(muted, kMonday, 470), "disabled: never due");
    Schedule lead = schedule;
    lead.remindMinutes = 30;
    Check(ReminderDue(lead, kMonday, 455), "30 min lead honoured");

    // Upsert / remove / validation.
    Schedule edited = schedule;
    auto changed = Make("mon-am", 1, 500, 590);
    changed.room = "建馆301";
    Check(Upsert(edited, changed) && edited.courses.size() == 4 &&
              edited.courses[0].startMinute == 500,
          "upsert replaces by id");
    Check(Upsert(edited, Make("new", 3, 480, 570)) && edited.courses.size() == 5, "upsert adds");
    Check(!Upsert(edited, Make("bad", 8, 480, 570)), "weekday 8 rejected");
    Check(!Upsert(edited, Make("bad", 1, 570, 570)), "empty interval rejected");
    Check(!Upsert(edited, Make("bad id!", 1, 480, 570)), "bad id rejected");
    Check(Remove(edited, "new") && !Remove(edited, "new"), "remove once");

    // JSON round trip, including text fields and parity.
    Schedule rich = schedule;
    rich.courses[0].period = "1-2节";
    rich.courses[0].room = "建馆301";
    rich.courses[0].teacher = "王老师";
    const auto encoded = Encode(rich, true);
    const auto decoded = Decode(encoded);
    Check(decoded && decoded->semesterStartDay == kMonday && decoded->courses.size() == 4 &&
              decoded->courses[0].room == "建馆301" && decoded->courses[1].parity == Parity::Odd &&
              decoded->courses[2].weekStart == 2,
          "JSON round trip");
    Check(decoded && Encode(*decoded) == Encode(rich), "JSON re-encode stable");
    Check(!Decode(""), "empty rejected");
    Check(!Decode("{\"version\":2}"), "wrong version rejected");
    Check(!Decode(encoded.substr(0, encoded.size() - 2)), "truncated rejected");
    Check(!Decode("{\"version\":1,\"semesterStartDay\":0,\"remindEnabled\":true,"
                  "\"remindMinutes\":15,\"courses\":[],\"extra\":1}"),
          "unknown field rejected");
    Check(!Decode("{\"version\":1,\"semesterStartDay\":0,\"remindEnabled\":true,"
                  "\"remindMinutes\":15,\"courses\":[{\"id\":\"a\",\"name\":\"x\",\"weekday\":9,"
                  "\"startMinute\":1,\"endMinute\":2,\"period\":\"\",\"room\":\"\",\"teacher\":\"\","
                  "\"weekStart\":1,\"weekEnd\":2,\"parity\":\"every\"}]}"),
          "invalid course rejects whole import");
    const auto one = DecodeCourse(EncodeCourse(rich.courses[0]));
    Check(one && one->id == "mon-am" && one->teacher == "王老师", "single course codec");
    Check(!DecodeCourse("{}"), "empty course rejected");

    if (failures == 0) std::printf("course_schedule_test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
