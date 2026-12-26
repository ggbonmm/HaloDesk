#pragma once
#include "core/course_schedule/course_schedule.h"
#include <optional>
#include <string>
#include <string_view>

// JSON form of a schedule: the stored file, the settings page state and the
// import/export format are all this one shape.
//   {"version":1,"semesterStartDay":0,"remindEnabled":true,"remindMinutes":15,
//    "courses":[{"id":"c1","name":"建筑设计","weekday":1,"startMinute":480,
//    "endMinute":570,"period":"1-2节","room":"建馆301","teacher":"",
//    "weekStart":1,"weekEnd":16,"parity":"every"|"odd"|"even"}]}
namespace lume::course_schedule {
// Bounded input; anything larger is rejected whole rather than truncated.
inline constexpr std::size_t kMaxJsonBytes = 256 * 1024;
std::string Encode(const Schedule& schedule, bool pretty = false);
// Strict: unknown fields, wrong types and invalid courses reject the whole
// document, so an import never silently drops entries.
std::optional<Schedule> Decode(std::string_view json);
// One course object, for the settings page's add/edit command.
std::optional<Course> DecodeCourse(std::string_view json);
std::string EncodeCourse(const Course& course);
}  // namespace lume::course_schedule
