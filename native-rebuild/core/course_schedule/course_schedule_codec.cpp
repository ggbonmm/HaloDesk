#include "core/course_schedule/course_schedule_codec.h"
#include "vendor/nlohmann/json.hpp"
#include <set>

namespace lume::course_schedule {
namespace {
using Json = nlohmann::json;

const char* ParityName(Parity parity) {
    return parity == Parity::Odd ? "odd" : parity == Parity::Even ? "even" : "every";
}
Json CourseJson(const Course& course) {
    return Json{{"id", course.id}, {"name", course.name}, {"weekday", course.weekday},
                {"startMinute", course.startMinute}, {"endMinute", course.endMinute},
                {"period", course.period}, {"room", course.room}, {"teacher", course.teacher},
                {"weekStart", course.weekStart}, {"weekEnd", course.weekEnd},
                {"parity", ParityName(course.parity)}};
}
bool ExactKeys(const Json& value, std::initializer_list<const char*> keys) {
    if (!value.is_object() || value.size() != keys.size()) return false;
    for (const char* key : keys)
        if (!value.contains(key)) return false;
    return true;
}
bool Integer(const Json& value, int& out) {
    if (!value.is_number_integer()) return false;
    const auto number = value.get<std::int64_t>();
    if (number < -1000000000 || number > 1000000000) return false;
    out = static_cast<int>(number);
    return true;
}
std::optional<Course> CourseFromJson(const Json& value) {
    if (!ExactKeys(value, {"id", "name", "weekday", "startMinute", "endMinute", "period",
                           "room", "teacher", "weekStart", "weekEnd", "parity"}))
        return std::nullopt;
    Course course;
    for (const char* key : {"id", "name", "period", "room", "teacher"}) {
        if (!value[key].is_string()) return std::nullopt;
    }
    course.id = value["id"].get<std::string>();
    course.name = value["name"].get<std::string>();
    course.period = value["period"].get<std::string>();
    course.room = value["room"].get<std::string>();
    course.teacher = value["teacher"].get<std::string>();
    if (!Integer(value["weekday"], course.weekday) ||
        !Integer(value["startMinute"], course.startMinute) ||
        !Integer(value["endMinute"], course.endMinute) ||
        !Integer(value["weekStart"], course.weekStart) ||
        !Integer(value["weekEnd"], course.weekEnd))
        return std::nullopt;
    if (!value["parity"].is_string()) return std::nullopt;
    const auto parity = value["parity"].get<std::string>();
    if (parity == "every") course.parity = Parity::Every;
    else if (parity == "odd") course.parity = Parity::Odd;
    else if (parity == "even") course.parity = Parity::Even;
    else return std::nullopt;
    if (!ValidCourse(course)) return std::nullopt;
    return course;
}
}  // namespace

std::string Encode(const Schedule& schedule, bool pretty) {
    Json courses = Json::array();
    for (const auto& course : schedule.courses) courses.push_back(CourseJson(course));
    const Json json{{"version", 1},
                    {"semesterStartDay", schedule.semesterStartDay},
                    {"remindEnabled", schedule.remindEnabled},
                    {"remindMinutes", schedule.remindMinutes},
                    {"courses", std::move(courses)}};
    return pretty ? json.dump(2) : json.dump();
}
std::string EncodeCourse(const Course& course) { return CourseJson(course).dump(); }

std::optional<Schedule> Decode(std::string_view text) {
    if (text.empty() || text.size() > kMaxJsonBytes) return std::nullopt;
    const auto json = Json::parse(text.begin(), text.end(), nullptr, false);
    if (!ExactKeys(json, {"version", "semesterStartDay", "remindEnabled", "remindMinutes", "courses"}))
        return std::nullopt;
    int version = 0;
    Schedule schedule;
    if (!Integer(json["version"], version) || version != 1 ||
        !Integer(json["semesterStartDay"], schedule.semesterStartDay) ||
        !json["remindEnabled"].is_boolean() ||
        !Integer(json["remindMinutes"], schedule.remindMinutes) ||
        !json["courses"].is_array() || json["courses"].size() > kMaxCourses)
        return std::nullopt;
    schedule.remindEnabled = json["remindEnabled"].get<bool>();
    std::set<std::string> ids;
    for (const auto& entry : json["courses"]) {
        auto course = CourseFromJson(entry);
        if (!course || !ids.insert(course->id).second) return std::nullopt;
        schedule.courses.push_back(std::move(*course));
    }
    if (!Valid(schedule)) return std::nullopt;
    return schedule;
}

std::optional<Course> DecodeCourse(std::string_view text) {
    if (text.empty() || text.size() > 8192) return std::nullopt;
    const auto json = Json::parse(text.begin(), text.end(), nullptr, false);
    if (json.is_discarded()) return std::nullopt;
    return CourseFromJson(json);
}
}  // namespace lume::course_schedule
