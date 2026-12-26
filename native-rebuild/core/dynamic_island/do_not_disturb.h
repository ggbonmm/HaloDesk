#pragma once
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

// Do-not-disturb (勿扰) decision logic for island notifications: a manual
// switch plus any number of weekly schedules, with an optional QQ / WeChat
// whitelist. Pure functions only -- no clock, file or platform access -- so
// the session supplies the local moment and the notice source, and this unit
// builds and tests anywhere.
//
// Semantics:
// - A schedule window is [startMinute, endMinute) in local minutes of day.
//   startMinute > endMinute crosses midnight: the evening part belongs to
//   the weekday in daysMask, and the after-midnight part belongs to the
//   previous weekday (Friday 22:00-07:00 covers Saturday 03:00, and does
//   not cover Saturday evening unless Saturday is also in the mask).
// - startMinute == endMinute never matches (no ambiguous 24-hour window);
//   validation rejects it before it can be stored.
// - daysMask bit 0 is Monday .. bit 6 is Sunday, referring to the day the
//   window starts. A zero mask never matches.
// - Manual takes priority over the schedule: manual on means do-not-disturb
//   is active regardless of the schedule switch or the clock. Manual off
//   does not cancel an active schedule window.
// - The whitelist exempts QQ / WeChat from silencing under both manual and
//   scheduled do-not-disturb; every other source is silenced while active.
// - An out-of-range moment never matches a schedule (fail open for the
//   schedule only); the manual switch still applies.
namespace lume::dynamic_island {

inline constexpr std::size_t kMaxDndSchedules = 8;
inline constexpr unsigned kDndAllDays = 0x7F;

enum class DndSource { Other, QQ, WeChat };

struct DndSchedule {
    bool enabled = true;
    int startMinute = 22 * 60;
    int endMinute = 7 * 60;
    unsigned daysMask = kDndAllDays;
    bool operator==(const DndSchedule& other) const {
        return enabled == other.enabled && startMinute == other.startMinute &&
               endMinute == other.endMinute && daysMask == other.daysMask;
    }
};

struct DndConfig {
    bool manual = false;
    bool scheduleEnabled = false;
    bool allowQQ = false;
    bool allowWeChat = false;
    std::vector<DndSchedule> schedules;
};

// Local wall-clock moment: weekday 0 = Monday .. 6 = Sunday.
struct DndMoment {
    int weekday = -1;
    int minuteOfDay = -1;
};

struct DndDecision {
    bool active = false;       // do-not-disturb is in effect right now
    bool silenced = false;     // this source must not pop (history still records)
    bool whitelisted = false;  // active, but this source is exempt
    bool manual = false;       // active because of the manual switch
    bool scheduled = false;    // a schedule window matches right now
    int scheduleIndex = -1;    // first matching schedule, or -1
};

bool ValidDndSchedule(const DndSchedule& schedule);
bool DndScheduleMatches(const DndSchedule& schedule, DndMoment moment);
DndDecision EvaluateDoNotDisturb(const DndConfig& config, DndMoment moment, DndSource source);

// Notice kind / icon keys used by the session ("qq", "wechat", "system",
// "battery", reminder kinds, ...). Only QQ and WeChat can be whitelisted;
// a WeChat system toast carries the "wechat" icon and maps to WeChat.
DndSource DndSourceFromKind(std::string_view kind);

// Strict "HH:MM" (00:00-23:59) to minutes of day; anything else is nullopt.
std::optional<int> ParseDndMinuteOfDay(std::string_view text);

}  // namespace lume::dynamic_island
