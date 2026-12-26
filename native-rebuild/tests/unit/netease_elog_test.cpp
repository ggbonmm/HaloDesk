// Pure-logic tests for the NetEase cloudmusic.elog parser/state machine.
// Synthetic lines only; no Windows, no real client log.
#include "platform/windows/dynamic_island/netease_elog.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

namespace elog = lume::platform::windows::netease_elog;

namespace {
int failures = 0;
void Check(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}
bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

// now = 1'000'000 ms wall, uptime now = 500'000 ms; event `agoMs` earlier.
constexpr std::int64_t kNow = 1000000;
constexpr std::int64_t kUptime = 500000;
std::string Line(const std::string& rest, std::int64_t agoMs, int pid = 16488) {
    return "[" + std::to_string(pid) + ":1792:1226/150000:" +
        std::to_string(kUptime - agoMs) + ":INFO:app.cpp(1231)] [2026-12-26 15:00:00] " + rest;
}
std::optional<elog::Event> Parse(const std::string& line) {
    return elog::ParseLine(line, kNow, kUptime);
}
std::string TrackJson(const char* id, const char* name, const char* artist, int durationMs) {
    return std::string("{\"id\":\"") + id +
        "\",\"displayOrder\":1,\"track\":{\"id\":\"" + id +
        "\",\"duration\":" + std::to_string(durationMs) + ",\"name\":\"" + name +
        "\",\"artists\":[{\"id\":\"1\",\"name\":\"" + artist +
        "\"}],\"album\":{\"id\":\"2\",\"name\":\"Album\"}}}";
}
}  // namespace

int main() {
    // Decode table is a bijection and newline has a stable encoded byte.
    bool seen[256] = {};
    for (int b = 0; b < 256; ++b) {
        const auto decoded = elog::DecodeByte(static_cast<std::uint8_t>(b));
        Check(!seen[decoded], "decode table bijection");
        seen[decoded] = true;
    }
    Check(elog::DecodeByte(elog::EncodedNewline()) == '\n', "encoded newline round-trips");

    // Track events.
    const auto play = Parse(Line(",\"playOneTrackInPlayingList\"," +
        TrackJson("123", "Song", "Singer", 200000), 10000));
    Check(play && play->kind == elog::EventKind::TrackPlay, "play-one parses");
    Check(play && play->track.songId == "123" && play->track.title == "Song" &&
        play->track.artist == "Singer" && play->track.album == "Album" &&
        Near(play->track.durationSec, 200), "track fields extracted");
    Check(play && play->eventTimeMs == kNow - 10000, "event time from uptime");

    elog::State state;
    state.Apply(*play);
    Check(state.HasTrack() && state.Playing(), "playing after play-one");
    Check(Near(state.PositionAt(kNow), 10), "position advances while playing");

    // Pause freezes position; resume continues from it.
    const auto pause = Parse(Line(",\"native播放state\",2,\"123_abc\"", 4000));
    Check(pause && pause->kind == elog::EventKind::Status && pause->status == 2,
        "status pause parses");
    state.Apply(*pause);
    Check(!state.Playing() && Near(state.PositionAt(kNow), 6), "paused position frozen");
    const auto resume = Parse(Line(",\"native播放state\",1,\"123_abc\"", 1000));
    state.Apply(*resume);
    Check(state.Playing() && Near(state.PositionAt(kNow), 7), "resume continues");

    // Seek re-anchors.
    const auto seek = Parse(Line(",\"setPlayingPosition\",42.5", 500));
    Check(seek && seek->kind == elog::EventKind::Seek && Near(seek->positionSec, 42.5),
        "seek parses");
    state.Apply(*seek);
    Check(Near(state.PositionAt(kNow), 43), "seek position");

    // checkPlayPrivilege sets a paused track; same-song re-announce keeps state.
    elog::State set;
    const auto setPlaying = Parse(Line(",\"checkPlayPrivilege\"," +
        TrackJson("9", "Other", "A/B", 100000), 2000));
    Check(setPlaying && setPlaying->kind == elog::EventKind::TrackSet, "check-privilege parses");
    set.Apply(*setPlaying);
    Check(set.HasTrack() && !set.Playing() && Near(set.PositionAt(kNow), 0),
        "set-playing starts paused at 0");

    // native load for an unknown song starts playback with duration.
    elog::State loaded;
    const auto started = Parse(Line(
        ",\"native播放资源load完成，开始播放\",{\"songId\":\"77\",\"songDuration\":\"180000\"}", 3000));
    Check(started && started->kind == elog::EventKind::Started && started->songId == "77" &&
        Near(started->track.durationSec, 180), "native load parses");
    loaded.Apply(*started);
    Check(loaded.Playing() && Near(loaded.PositionAt(kNow), 3), "load starts playing");

    // Exit: renderer pid ignored, app pid and exitApp reset.
    const auto rendererExit = Parse(Line("Process 9999 exited.", 100, 555));
    Check(rendererExit && rendererExit->kind == elog::EventKind::Exit &&
        rendererExit->exitedPid == 9999, "process exit parses");
    state.Apply(*rendererExit);
    Check(state.HasTrack(), "renderer exit ignored");
    const auto appExit = Parse(Line("Process 16488 exited.", 50, 555));
    state.Apply(*appExit);
    Check(!state.HasTrack(), "app exit resets");

    // Truncated track JSON (client logs a cut-off copy) still yields fields.
    std::string truncated = TrackJson("5", "Cut", "Singer", 120000);
    truncated.resize(truncated.size() - 30);
    const auto cut = Parse(Line(",\"playOneTrackInPlayingList\"," + truncated, 0));
    Check(cut && cut->track.songId == "5" && cut->track.title == "Cut",
        "truncated JSON tolerated");

    // Unicode escapes in titles.
    const auto escaped = Parse(Line(",\"playOneTrackInPlayingList\"," +
        TrackJson("6", "\\u53ef\\u4e0d\\u53ef\\u4ee5", "Singer", 1000), 0));
    Check(escaped && escaped->track.title == "\xe5\x8f\xaf\xe4\xb8\x8d\xe5\x8f\xaf\xe4\xbb\xa5",
        "unicode escape decoded to UTF-8");

    // Non-event lines are ignored.
    Check(!Parse(Line(",\"someOtherEvent\",{}", 0)), "unknown event ignored");
    Check(!Parse("no header here"), "headerless line ignored");

    if (failures) {
        std::cerr << failures << " netease elog checks failed\n";
        return 1;
    }
    std::cout << "passed netease elog checks\n";
    return 0;
}
