#pragma once
#include "core/dynamic_island/do_not_disturb.h"
#include "core/settings/file_store.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::shell {
struct IslandNotificationSettings {
    bool waterEnabled = false;
    int waterIntervalMinutes = 60;
    int waterGoal = 8;
    bool standEnabled = false;
    int standIntervalMinutes = 60;
    bool sleepEnabled = false;
    std::string sleepTime = "23:30";
    int sleepLeadMinutes = 30;
    bool offWorkEnabled = false;
    std::string offWorkTime = "18:00";
    std::string offWorkStyle = "default";
    bool weatherSevere = false;
    bool weatherRain = false;
    bool weatherTemperatureDrop = false;
    int temperatureDropDegrees = 5;
    bool messagesQQ = false;
    bool messagesWeChat = false;
    // Read WeChat message content from its conversation list (UI Automation).
    bool messagesWeChatUia = true;
    // Generic Windows notification-center toasts from all other apps.
    bool messagesSystem = true;
    bool messagePreview = false;
    int messageCooldownSeconds = 30;
    bool updateEnabled = true;
    bool batteryLowEnabled = true;
    int batteryLowThreshold = 20;
    bool batteryTieredAlerts = true;
    bool batteryFullEnabled = true;
    bool batteryConnectEnabled = true;
    // Do-not-disturb: manual switch wins over the weekly schedules; while
    // active, island notices are silenced (still recorded in history)
    // except whitelisted QQ / WeChat. Defaults keep existing behaviour.
    bool dndManual = false;
    bool dndScheduleEnabled = false;
    bool dndAllowQQ = false;
    bool dndAllowWeChat = false;
    std::vector<dynamic_island::DndSchedule> dndSchedules;
};

// Page preferences only. Reading or saving these settings never grants access,
// starts a scheduler, or subscribes to notifications from another application.
class IslandNotificationPreferences final {
public:
    IslandNotificationPreferences(settings::IFileStore&, const std::string& islandPreferencesPath);
    std::optional<std::wstring> Handle(std::wstring_view);
    std::wstring State() const;
    const IslandNotificationSettings& Snapshot() const { return preferences_; }
private:
    void Load();
    bool Commit(const IslandNotificationSettings&);
    std::wstring State(bool applied, bool saved) const;
    settings::IFileStore& files_;
    std::string path_;
    IslandNotificationSettings preferences_;
    std::uint64_t revision_ = 0;
    std::string loaded_ = "fresh";
    std::string error_;
};
}  // namespace lume::shell
