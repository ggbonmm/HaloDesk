#include "core/dynamic_island/do_not_disturb.h"
#include <cstdio>

namespace {
int failures = 0;
void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}
using namespace lume::dynamic_island;
// Weekday: 0 Mon .. 4 Fri, 5 Sat, 6 Sun. Minute helpers keep cases readable.
constexpr int At(int hour, int minute = 0) { return hour * 60 + minute; }
constexpr unsigned Mon = 1u << 0, Tue = 1u << 1, Fri = 1u << 4, Sat = 1u << 5, Sun = 1u << 6;
constexpr unsigned Weekdays = Mon | Tue | (1u << 2) | (1u << 3) | Fri;
}  // namespace

int main() {
    // Defaults: everything off, nothing silenced (existing behaviour kept).
    {
        const DndConfig config;
        const auto d = EvaluateDoNotDisturb(config, {0, At(23)}, DndSource::Other);
        Check("default config is inactive", !d.active && !d.silenced && !d.manual && !d.scheduled);
        const auto withSchedules = EvaluateDoNotDisturb(
            DndConfig{false, false, false, false, {{true, At(22), At(7), kDndAllDays}}},
            {0, At(23)}, DndSource::QQ);
        Check("schedules inert while schedule switch off", !withSchedules.active && !withSchedules.silenced);
    }

    // Same-day window boundaries: [start, end).
    {
        const DndSchedule work{true, At(9), At(18), Weekdays};
        Check("same-day before start", !DndScheduleMatches(work, {0, At(8, 59)}));
        Check("same-day at start", DndScheduleMatches(work, {0, At(9)}));
        Check("same-day last minute", DndScheduleMatches(work, {4, At(17, 59)}));
        Check("same-day at end excluded", !DndScheduleMatches(work, {0, At(18)}));
        Check("same-day weekend excluded", !DndScheduleMatches(work, {5, At(10)}));
        Check("disabled schedule never matches",
              !DndScheduleMatches(DndSchedule{false, At(9), At(18), Weekdays}, {0, At(10)}));
        Check("zero day mask never matches",
              !DndScheduleMatches(DndSchedule{true, At(9), At(18), 0}, {0, At(10)}));
    }

    // Cross-midnight window belongs to its starting weekday.
    {
        const DndSchedule night{true, At(22), At(7), Fri};
        Check("cross-midnight friday evening", DndScheduleMatches(night, {4, At(22)}));
        Check("cross-midnight friday late", DndScheduleMatches(night, {4, At(23, 59)}));
        Check("cross-midnight saturday small hours", DndScheduleMatches(night, {5, At(0)}));
        Check("cross-midnight saturday before end", DndScheduleMatches(night, {5, At(6, 59)}));
        Check("cross-midnight saturday at end excluded", !DndScheduleMatches(night, {5, At(7)}));
        Check("cross-midnight saturday evening not covered", !DndScheduleMatches(night, {5, At(22, 30)}));
        Check("cross-midnight friday small hours need thursday",
              !DndScheduleMatches(night, {4, At(3)}));
        Check("cross-midnight daytime gap", !DndScheduleMatches(night, {4, At(12)}));
        const DndSchedule sundayNight{true, At(23), At(6), Sun};
        Check("cross-midnight week wrap sun->mon", DndScheduleMatches(sundayNight, {0, At(5)}));
        Check("cross-midnight week wrap monday evening excluded",
              !DndScheduleMatches(sundayNight, {0, At(23, 30)}));
    }

    // Multiple schedules: any match activates, first match reported.
    {
        DndConfig config;
        config.scheduleEnabled = true;
        config.schedules = {{true, At(9), At(12), Mon}, {true, At(22), At(7), kDndAllDays},
                            {false, At(13), At(14), kDndAllDays}};
        const auto morning = EvaluateDoNotDisturb(config, {0, At(10)}, DndSource::Other);
        Check("multi first schedule matches", morning.active && morning.scheduled &&
              morning.scheduleIndex == 0 && morning.silenced);
        const auto night = EvaluateDoNotDisturb(config, {2, At(23)}, DndSource::Other);
        Check("multi second schedule matches", night.active && night.scheduleIndex == 1);
        const auto disabledOnly = EvaluateDoNotDisturb(config, {0, At(13, 30)}, DndSource::Other);
        Check("multi disabled schedule ignored", !disabledOnly.active && disabledOnly.scheduleIndex == -1);
        const auto gap = EvaluateDoNotDisturb(config, {1, At(10)}, DndSource::Other);
        Check("multi weekday filtering", !gap.active);
    }

    // Manual priority: on wins over clock and schedule switch; off does not
    // cancel an active schedule window.
    {
        DndConfig config;
        config.manual = true;
        const auto d = EvaluateDoNotDisturb(config, {2, At(12)}, DndSource::Other);
        Check("manual on silences outside any window", d.active && d.manual && !d.scheduled && d.silenced);
        config.scheduleEnabled = true;
        config.schedules = {{true, At(22), At(7), kDndAllDays}};
        const auto both = EvaluateDoNotDisturb(config, {2, At(23)}, DndSource::Other);
        Check("manual and schedule both reported", both.active && both.manual && both.scheduled);
        config.manual = false;
        const auto scheduledOnly = EvaluateDoNotDisturb(config, {2, At(23)}, DndSource::Other);
        Check("manual off keeps schedule active", scheduledOnly.active && scheduledOnly.silenced);
    }

    // Whitelist: QQ / WeChat optionally exempt, others never.
    {
        DndConfig config;
        config.manual = true;
        config.allowWeChat = true;
        const auto wechat = EvaluateDoNotDisturb(config, {0, At(12)}, DndSource::WeChat);
        Check("whitelisted wechat passes manual dnd", wechat.active && wechat.whitelisted && !wechat.silenced);
        const auto qq = EvaluateDoNotDisturb(config, {0, At(12)}, DndSource::QQ);
        Check("non-whitelisted qq silenced", qq.silenced && !qq.whitelisted);
        config.allowQQ = true;
        config.manual = false;
        config.scheduleEnabled = true;
        config.schedules = {{true, At(22), At(7), kDndAllDays}};
        Check("whitelisted qq passes scheduled dnd",
              !EvaluateDoNotDisturb(config, {0, At(23)}, DndSource::QQ).silenced);
        Check("other source silenced despite whitelist",
              EvaluateDoNotDisturb(config, {0, At(23)}, DndSource::Other).silenced);
        Check("whitelist irrelevant while inactive",
              !EvaluateDoNotDisturb(config, {0, At(12)}, DndSource::QQ).whitelisted);
    }

    // Invalid input fails closed for storage, open for the schedule only.
    {
        Check("valid schedule accepted", ValidDndSchedule({true, At(22), At(7), kDndAllDays}));
        Check("equal start/end invalid", !ValidDndSchedule({true, At(22), At(22), kDndAllDays}));
        Check("minute out of range invalid", !ValidDndSchedule({true, At(24), At(7), kDndAllDays}) &&
              !ValidDndSchedule({true, -1, At(7), kDndAllDays}));
        Check("day mask overflow invalid", !ValidDndSchedule({true, At(22), At(7), 1u << 7}));
        DndConfig config;
        config.scheduleEnabled = true;
        config.schedules = {{true, At(22), At(7), kDndAllDays}};
        Check("invalid moment does not match schedule",
              !EvaluateDoNotDisturb(config, {-1, -1}, DndSource::Other).active &&
              !EvaluateDoNotDisturb(config, {7, At(23)}, DndSource::Other).active &&
              !EvaluateDoNotDisturb(config, {0, At(24)}, DndSource::Other).active);
        config.manual = true;
        Check("manual still applies with invalid moment",
              EvaluateDoNotDisturb(config, {-1, -1}, DndSource::Other).silenced);
    }

    // Source mapping and strict time parsing.
    {
        Check("kind qq maps to QQ", DndSourceFromKind("qq") == DndSource::QQ);
        Check("kind wechat maps to WeChat", DndSourceFromKind("wechat") == DndSource::WeChat);
        for (const char* kind : {"system", "battery", "water", "update", "todo", ""})
            Check("other kinds are not whitelisted sources", DndSourceFromKind(kind) == DndSource::Other);
        Check("parse 00:00", ParseDndMinuteOfDay("00:00") == 0);
        Check("parse 23:59", ParseDndMinuteOfDay("23:59") == At(23, 59));
        for (const char* bad : {"24:00", "8:00", "18:60", "18:0", "18:00:00", " 18:00", "", "ab:cd"})
            Check("parse rejects malformed time", !ParseDndMinuteOfDay(bad).has_value());
    }

    if (failures) std::printf("DO_NOT_DISTURB_FAIL failures=%d\n", failures);
    else std::printf("DO_NOT_DISTURB_PASS\n");
    return failures ? 1 : 0;
}
