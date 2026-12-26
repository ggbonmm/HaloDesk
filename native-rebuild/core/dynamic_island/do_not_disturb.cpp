#include "core/dynamic_island/do_not_disturb.h"

namespace lume::dynamic_island {
namespace {
bool ValidMinute(int minute) { return minute >= 0 && minute < 24 * 60; }
bool DayInMask(unsigned mask, int weekday) {
    return weekday >= 0 && weekday < 7 && (mask & (1u << weekday)) != 0;
}
}  // namespace

bool ValidDndSchedule(const DndSchedule& schedule) {
    return ValidMinute(schedule.startMinute) && ValidMinute(schedule.endMinute) &&
           schedule.startMinute != schedule.endMinute &&
           (schedule.daysMask & ~kDndAllDays) == 0;
}

bool DndScheduleMatches(const DndSchedule& schedule, DndMoment moment) {
    if (!schedule.enabled || !ValidDndSchedule(schedule)) return false;
    if (moment.weekday < 0 || moment.weekday > 6 || !ValidMinute(moment.minuteOfDay)) return false;
    if (schedule.startMinute < schedule.endMinute)
        return DayInMask(schedule.daysMask, moment.weekday) &&
               moment.minuteOfDay >= schedule.startMinute &&
               moment.minuteOfDay < schedule.endMinute;
    // Crosses midnight: evening of a masked day, or the small hours after one.
    if (moment.minuteOfDay >= schedule.startMinute)
        return DayInMask(schedule.daysMask, moment.weekday);
    if (moment.minuteOfDay < schedule.endMinute)
        return DayInMask(schedule.daysMask, (moment.weekday + 6) % 7);
    return false;
}

DndDecision EvaluateDoNotDisturb(const DndConfig& config, DndMoment moment, DndSource source) {
    DndDecision decision;
    decision.manual = config.manual;
    if (config.scheduleEnabled) {
        for (std::size_t i = 0; i < config.schedules.size(); ++i) {
            if (DndScheduleMatches(config.schedules[i], moment)) {
                decision.scheduled = true;
                decision.scheduleIndex = static_cast<int>(i);
                break;
            }
        }
    }
    decision.active = decision.manual || decision.scheduled;
    decision.whitelisted = decision.active &&
        ((source == DndSource::QQ && config.allowQQ) ||
         (source == DndSource::WeChat && config.allowWeChat));
    decision.silenced = decision.active && !decision.whitelisted;
    return decision;
}

DndSource DndSourceFromKind(std::string_view kind) {
    if (kind == "qq") return DndSource::QQ;
    if (kind == "wechat") return DndSource::WeChat;
    return DndSource::Other;
}

std::optional<int> ParseDndMinuteOfDay(std::string_view text) {
    if (text.size() != 5 || text[2] != ':') return std::nullopt;
    for (const auto index : {0, 1, 3, 4})
        if (text[index] < '0' || text[index] > '9') return std::nullopt;
    const int hour = (text[0] - '0') * 10 + (text[1] - '0');
    const int minute = (text[3] - '0') * 10 + (text[4] - '0');
    if (hour > 23 || minute > 59) return std::nullopt;
    return hour * 60 + minute;
}

}  // namespace lume::dynamic_island
