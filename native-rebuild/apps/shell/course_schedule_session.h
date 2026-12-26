#pragma once
#include "apps/shell/material_selection_request.h"
#include "core/course_schedule/course_schedule.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "core/widget/widget_preferences.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
namespace lume::shell {
// The course schedule on the desktop: today's courses with the next one
// highlighted. Courses are entered on the settings page and kept beside the
// window preferences in "<path>.courses" (the import/export JSON shape).
// Single instance: one student, one timetable.
class CourseScheduleSession final {
public:
    using Notify = std::function<void(const std::wstring&, bool)>;
    // Fired once per course occurrence when the island reminder comes due.
    using Reminder = std::function<void(const course_schedule::Course&, int minutesUntil)>;
    CourseScheduleSession(HINSTANCE, std::string path, Notify, std::function<void()> settings,
                          settings::IFileStore* files = nullptr);
    ~CourseScheduleSession();
    bool Restore();
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    void SetGlassScope(uint32_t scope);
    void SetReminderHandler(Reminder);
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    // The settings page's add/edit (one course JSON) and import (whole
    // schedule JSON); payloads arrive hex-encoded like the organizer rename.
    std::optional<std::wstring> HandlePayload(bool importSchedule, const std::string& json);
    std::wstring State() const;
    void Shutdown();
    bool Running() const;
    HWND Handle() const;
    const widget::Preferences& Snapshot() const;
    const course_schedule::Schedule& Schedule() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace lume::shell
