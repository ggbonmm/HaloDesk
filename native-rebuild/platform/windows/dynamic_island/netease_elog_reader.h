#pragma once
#include "core/dynamic_island/island_model.h"
#include <optional>

namespace lume::platform::windows {

// NetEase Cloud Music now-playing source for the island. The desktop
// client registers no GSMTC session, so this reads its local playback log
// (cloudmusic.elog, see netease_elog.h) incrementally on Snapshot() calls
// (throttled) and synthesizes a Media snapshot. Control goes through
// system media keys, sent only while cloudmusic.exe is actually running
// so another player is never toggled by mistake. Call from one thread.
class NeteaseElogReader final {
public:
    NeteaseElogReader();
    ~NeteaseElogReader();
    NeteaseElogReader(const NeteaseElogReader&) = delete;
    NeteaseElogReader& operator=(const NeteaseElogReader&) = delete;
    // Current NetEase track, or nullopt when the client is not running or
    // no track is known. app is "cloudmusic.exe", id is "netease:<songId>".
    std::optional<dynamic_island::Media> Snapshot();
    // Toggle/Previous/Next via media keys. False when NetEase is not
    // running or the action is not a transport action.
    bool Control(dynamic_island::Action action);

private:
    struct Impl;
    Impl* impl_;
};
}  // namespace lume::platform::windows
