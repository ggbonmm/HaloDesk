#pragma once
#include "core/course_schedule/course_schedule.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <vector>
namespace lume::platform::windows {
// Today's courses as a list; the next (or current) one is highlighted.
// `today` is sorted earliest first, `nextId` empty when nothing is left.
struct CourseScheduleReading {
    std::vector<course_schedule::Course> today;
    std::string nextId;
    bool nextInProgress = false;
    int week = 0;          // Teaching week, 0 = semester start unset.
    bool beforeSemester = false;
    bool hasCourses = false;
};
void DrawCourseSchedule(WidgetCanvas&, float width, float height,
                        const CourseScheduleReading&, int weekday, int minuteOfDay);
}
