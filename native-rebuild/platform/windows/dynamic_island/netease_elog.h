#pragma once
// Pure parsing of NetEase Cloud Music's local playback log
// (%LOCALAPPDATA%\NetEase\CloudMusic\cloudmusic.elog).
//
// The NetEase desktop client (3.0+) does not register a Windows GSMTC
// session, so the island cannot see it through SystemMediaSession. It does
// append playback events to cloudmusic.elog, byte-substitution encoded.
// The encoding table and event vocabulary below follow the community
// reverse engineering in dsh-pet-qqmusic (MIT) and dsh-cloudmusic-player
// (MIT), themselves ported from netease-cloudmusic-detector (MIT):
//   - "playOneTrackInPlayingList" / "checkPlayPrivilege": track JSON
//     (id/name/artists/album/duration in ms)
//   - "native...load..." with {"songId":...}: playback actually started
//   - "setPlayingPosition",<seconds>: seek target
//   - "native...state",<n>: 1 = playing, 2 = paused
//   - "exitApp" / "Process <pid> exited": client exit
// Only track metadata and progress are read; signed musicurl values in the
// log are never extracted. This header is platform-free so the parser and
// state machine can be unit-tested anywhere.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lume::platform::windows::netease_elog {

// Byte-substitution decode table for the elog stream.
inline std::uint8_t DecodeByte(std::uint8_t b) noexcept {
    const int high = b >> 4;
    const int low = b & 0x0f;
    const int hex = (high ^ ((low + 8) % 16)) % 16;
    return static_cast<std::uint8_t>((hex * 16 + (b >> 6) * 4 + ((~high) & 3)) & 0xff);
}
// The encoded form of '\n' in the raw stream (line separator before decode).
inline std::uint8_t EncodedNewline() noexcept {
    for (int b = 0; b < 256; ++b)
        if (DecodeByte(static_cast<std::uint8_t>(b)) == '\n') return static_cast<std::uint8_t>(b);
    return 0;
}
inline std::string Decode(std::string_view raw) {
    std::string out(raw);
    for (auto& c : out) c = static_cast<char>(DecodeByte(static_cast<std::uint8_t>(c)));
    return out;
}

struct Track {
    std::string songId;   // UTF-8
    std::string title;    // UTF-8
    std::string artist;   // UTF-8, multiple artists joined with '/'
    std::string album;    // UTF-8
    double durationSec = 0;
};

enum class EventKind { TrackSet, TrackPlay, Started, Seek, Status, Exit };
struct Event {
    EventKind kind = EventKind::Status;
    std::int64_t eventTimeMs = 0;  // wall clock, derived from header uptime
    std::uint32_t pid = 0;
    Track track;                   // TrackSet / TrackPlay
    std::string songId;            // Started
    double positionSec = 0;        // Seek
    int status = 0;                // Status: 1 playing, 2 paused
    std::uint32_t exitedPid = 0;   // Exit via "Process <pid> exited"; 0 = exitApp
};

namespace detail {
inline bool IsDigit(char c) noexcept { return c >= '0' && c <= '9'; }
// Parses "[pid:tid:MMDD/HHMMSS:uptimeMs:LEVEL:file(line)] ..." headers.
// Returns pid and uptime; false when the line has no such header.
inline bool ParseHeader(std::string_view line, std::uint32_t& pid, std::int64_t& uptimeMs) noexcept {
    if (line.empty() || line.front() != '[') return false;
    std::size_t i = 1;
    auto number = [&](std::int64_t& value) noexcept {
        if (i >= line.size() || !IsDigit(line[i])) return false;
        value = 0;
        while (i < line.size() && IsDigit(line[i])) {
            value = value * 10 + (line[i] - '0');
            ++i;
        }
        return true;
    };
    std::int64_t parsedPid = 0, tid = 0;
    if (!number(parsedPid)) return false;
    if (i >= line.size() || line[i++] != ':') return false;
    if (!number(tid)) return false;
    if (i >= line.size() || line[i++] != ':') return false;
    // MMDD/HHMMSS
    for (int n = 0; n < 4; ++n) if (i >= line.size() || !IsDigit(line[i++])) return false;
    if (i >= line.size() || line[i++] != '/') return false;
    for (int n = 0; n < 6; ++n) if (i >= line.size() || !IsDigit(line[i++])) return false;
    if (i >= line.size() || line[i++] != ':') return false;
    if (!number(uptimeMs)) return false;
    if (i >= line.size() || line[i] != ':') return false;
    pid = static_cast<std::uint32_t>(parsedPid);
    return true;
}
inline void AppendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xc0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xe0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    }
}
// Reads a JSON string starting at the opening quote; advances past the
// closing quote. Handles the standard escapes including \uXXXX pairs.
inline bool JsonString(std::string_view text, std::size_t& i, std::string& out) {
    if (i >= text.size() || text[i] != '"') return false;
    ++i;
    out.clear();
    auto hex4 = [&](std::uint32_t& value) {
        if (i + 4 > text.size()) return false;
        value = 0;
        for (int n = 0; n < 4; ++n) {
            const char c = text[i++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    };
    while (i < text.size()) {
        const char c = text[i++];
        if (c == '"') return true;
        if (c != '\\') { out += c; continue; }
        if (i >= text.size()) return false;
        switch (text[i++]) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xd800 && cp <= 0xdbff && i + 6 <= text.size() &&
                    text[i] == '\\' && text[i + 1] == 'u') {
                    i += 2;
                    std::uint32_t low = 0;
                    if (!hex4(low)) return false;
                    if (low >= 0xdc00 && low <= 0xdfff)
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    else
                        cp = 0xfffd;
                }
                AppendUtf8(out, cp);
                break;
            }
            default: return false;
        }
    }
    return false;
}
// Finds "key":<string> at or after `from`; returns value and end position.
inline bool JsonStringField(std::string_view text, std::string_view key, std::size_t from,
                            std::string& out, std::size_t& end) {
    const std::string needle = "\"" + std::string(key) + "\"";
    std::size_t at = text.find(needle, from);
    while (at != std::string_view::npos) {
        std::size_t i = at + needle.size();
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        if (i < text.size() && text[i] == ':') {
            ++i;
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
            if (i < text.size() && text[i] == '"' && JsonString(text, i, out)) {
                end = i;
                return true;
            }
        }
        at = text.find(needle, at + 1);
    }
    return false;
}
inline bool JsonNumberField(std::string_view text, std::string_view key, std::size_t from,
                            double& out) {
    const std::string needle = "\"" + std::string(key) + "\"";
    std::size_t at = text.find(needle, from);
    while (at != std::string_view::npos) {
        std::size_t i = at + needle.size();
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        if (i < text.size() && text[i] == ':') {
            ++i;
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
            const std::size_t start = i;
            if (i < text.size() && text[i] == '-') ++i;
            bool any = false;
            double value = 0, scale = 1;
            while (i < text.size() && IsDigit(text[i])) {
                value = value * 10 + (text[i++] - '0');
                any = true;
            }
            if (i < text.size() && text[i] == '.') {
                ++i;
                while (i < text.size() && IsDigit(text[i])) {
                    scale /= 10;
                    value += (text[i++] - '0') * scale;
                    any = true;
                }
            }
            if (any) {
                out = text[start] == '-' ? -value : value;
                return true;
            }
        }
        at = text.find(needle, at + 1);
    }
    return false;
}
// Extracts the track object from a playOneTrackInPlayingList /
// checkPlayPrivilege line. The JSON may be truncated at the tail (the
// client logs a cut-off copy), so fields are scanned, not fully parsed.
inline bool ExtractTrack(std::string_view line, Track& track) {
    const std::size_t trackAt = line.find("\"track\"");
    const std::size_t from = trackAt == std::string_view::npos ? 0 : trackAt;
    std::size_t end = from;
    if (!JsonStringField(line, "id", from, track.songId, end) || track.songId.empty()) {
        double numericId = 0;
        if (!JsonNumberField(line, "id", from, numericId) || numericId <= 0) return false;
        track.songId = std::to_string(static_cast<std::int64_t>(numericId));
    }
    JsonStringField(line, "name", from, track.title, end);
    double durationMs = 0;
    if (JsonNumberField(line, "duration", from, durationMs) && durationMs > 0)
        track.durationSec = durationMs / 1000.0;
    // artists: [{"id":..,"name":..}, ...]
    const std::size_t artistsAt = line.find("\"artists\"", from);
    if (artistsAt != std::string_view::npos) {
        const std::size_t open = line.find('[', artistsAt);
        const std::size_t close = open == std::string_view::npos
            ? std::string_view::npos : line.find(']', open);
        if (open != std::string_view::npos && close != std::string_view::npos) {
            std::size_t cursor = open;
            std::string name;
            while (JsonStringField(line.substr(0, close), "name", cursor, name, cursor)) {
                if (!name.empty()) {
                    if (!track.artist.empty()) track.artist += '/';
                    track.artist += name;
                }
            }
        }
    }
    const std::size_t albumAt = line.find("\"album\"", from);
    if (albumAt != std::string_view::npos) {
        std::size_t albumEnd = albumAt;
        JsonStringField(line, "name", albumAt, track.album, albumEnd);
    }
    if (track.album.empty()) {
        std::size_t albumEnd = from;
        JsonStringField(line, "albumName", from, track.album, albumEnd);
    }
    return true;
}
inline bool NumberAfter(std::string_view line, std::string_view marker, double& out) {
    const std::size_t at = line.find(marker);
    if (at == std::string_view::npos) return false;
    std::size_t i = at + marker.size();
    while (i < line.size() && (line[i] == ' ' || line[i] == ',' || line[i] == '\t')) ++i;
    const std::size_t start = i;
    if (i < line.size() && line[i] == '-') ++i;
    bool any = false;
    double value = 0, scale = 1;
    while (i < line.size() && IsDigit(line[i])) { value = value * 10 + (line[i++] - '0'); any = true; }
    if (i < line.size() && line[i] == '.') {
        ++i;
        while (i < line.size() && IsDigit(line[i])) {
            scale /= 10;
            value += (line[i++] - '0') * scale;
            any = true;
        }
    }
    if (!any) return false;
    out = line[start] == '-' ? -value : value;
    return true;
}
}  // namespace detail

// Parses one decoded log line. nowMs/uptimeNowMs anchor the header's
// system-uptime timestamp to wall clock.
inline std::optional<Event> ParseLine(std::string_view line, std::int64_t nowMs,
                                      std::int64_t uptimeNowMs) {
    std::uint32_t pid = 0;
    std::int64_t uptimeMs = 0;
    if (!detail::ParseHeader(line, pid, uptimeMs)) return std::nullopt;
    Event event;
    event.pid = pid;
    event.eventTimeMs = nowMs - (uptimeNowMs - uptimeMs);
    if (line.find("exitApp") != std::string_view::npos) {
        event.kind = EventKind::Exit;
        return event;
    }
    const std::size_t exited = line.find("Process ");
    if (exited != std::string_view::npos &&
        line.find(" exited", exited) != std::string_view::npos) {
        double exitedPid = 0;
        if (detail::NumberAfter(line.substr(exited), "Process", exitedPid) && exitedPid > 0) {
            event.kind = EventKind::Exit;
            event.exitedPid = static_cast<std::uint32_t>(exitedPid);
            return event;
        }
    }
    if (line.find("\"checkPlayPrivilege\"") != std::string_view::npos) {
        event.kind = EventKind::TrackSet;
        if (detail::ExtractTrack(line, event.track)) return event;
        return std::nullopt;
    }
    if (line.find("\"playOneTrackInPlayingList\"") != std::string_view::npos) {
        event.kind = EventKind::TrackPlay;
        if (detail::ExtractTrack(line, event.track)) return event;
        return std::nullopt;
    }
    if (line.find("\"setPlayingPosition\"") != std::string_view::npos) {
        double position = 0;
        if (!detail::NumberAfter(line, "\"setPlayingPosition\"", position)) return std::nullopt;
        event.kind = EventKind::Seek;
        event.positionSec = position < 0 ? 0 : position;
        return event;
    }
    if (line.find("\"native") != std::string_view::npos &&
        line.find("state\"") != std::string_view::npos) {
        // "native<...>state",<n> — the number follows the closing quote.
        const std::size_t stateAt = line.find("state\"");
        double status = 0;
        if (!detail::NumberAfter(line.substr(stateAt), "state\"", status)) return std::nullopt;
        event.kind = EventKind::Status;
        event.status = static_cast<int>(status);
        return event;
    }
    if (line.find("\"native") != std::string_view::npos &&
        line.find("load") != std::string_view::npos &&
        line.find("\"songId\"") != std::string_view::npos) {
        std::size_t end = 0;
        if (!detail::JsonStringField(line, "songId", 0, event.songId, end) || event.songId.empty())
            return std::nullopt;
        event.kind = EventKind::Started;
        // songDuration arrives as a string of milliseconds.
        std::string durationText;
        if (detail::JsonStringField(line, "songDuration", 0, durationText, end)) {
            double ms = 0;
            for (char c : durationText)
                if (detail::IsDigit(c)) ms = ms * 10 + (c - '0');
            event.track.durationSec = ms / 1000.0;
        }
        event.track.songId = event.songId;
        return event;
    }
    return std::nullopt;
}

// Playback state rebuilt by replaying elog events in order.
class State final {
public:
    void Reset() { *this = State{}; }
    bool HasTrack() const noexcept { return !track_.songId.empty(); }
    const Track& CurrentTrack() const noexcept { return track_; }
    bool Playing() const noexcept { return HasTrack() && !pausing_; }
    std::int64_t LastEventMs() const noexcept { return lastEventMs_; }
    std::uint32_t AppPid() const noexcept { return appPid_; }
    double PositionAt(std::int64_t nowMs) const noexcept {
        double position = pausing_
            ? positionSec_
            : static_cast<double>(nowMs - relativeTimeMs_) / 1000.0;
        if (position < 0) position = 0;
        if (track_.durationSec > 0 && position > track_.durationSec)
            position = track_.durationSec;
        return position;
    }
    void Apply(const Event& event) {
        if (event.kind == EventKind::Exit) {
            // Renderer processes log the same sentence; only the process
            // that emitted playback events (or exitApp) ends the session.
            if (event.exitedPid != 0 && appPid_ != 0 && event.exitedPid != appPid_) return;
            Reset();
            return;
        }
        if (event.pid != 0) appPid_ = event.pid;
        switch (event.kind) {
            case EventKind::TrackSet:
            case EventKind::TrackPlay: {
                if (event.track.songId.empty() || event.track.songId == track_.songId) {
                    // Same song re-announced: refresh metadata only.
                    if (!event.track.title.empty()) track_ = event.track;
                    return;
                }
                track_ = event.track;
                pausing_ = event.kind == EventKind::TrackSet;
                positionSec_ = 0;
                relativeTimeMs_ = pausing_ ? 0 : event.eventTimeMs;
                anchored_ = false;
                break;
            }
            case EventKind::Started: {
                if (event.songId.empty()) return;
                if (event.songId == track_.songId) {
                    // True audible start: correct buffering lead-in unless a
                    // seek/status already anchored the position.
                    const double position = PositionAt(event.eventTimeMs);
                    const bool ended = track_.durationSec > 0 &&
                        position >= track_.durationSec - 0.25;
                    if (!pausing_ && (!anchored_ || ended)) {
                        relativeTimeMs_ = event.eventTimeMs;
                        anchored_ = false;
                    }
                    if (track_.durationSec <= 0 && event.track.durationSec > 0)
                        track_.durationSec = event.track.durationSec;
                    return;
                }
                track_ = event.track;
                pausing_ = false;
                positionSec_ = 0;
                relativeTimeMs_ = event.eventTimeMs;
                anchored_ = false;
                break;
            }
            case EventKind::Seek: {
                if (!HasTrack()) return;
                if (pausing_) {
                    positionSec_ = event.positionSec;
                    relativeTimeMs_ = 0;
                } else {
                    relativeTimeMs_ = event.eventTimeMs -
                        static_cast<std::int64_t>(event.positionSec * 1000);
                    positionSec_ = 0;
                }
                anchored_ = true;
                break;
            }
            case EventKind::Status: {
                if (!HasTrack()) return;
                const double current = PositionAt(event.eventTimeMs);
                pausing_ = event.status == 2;
                if (pausing_) {
                    positionSec_ = current;
                    relativeTimeMs_ = 0;
                } else {
                    relativeTimeMs_ = event.eventTimeMs -
                        static_cast<std::int64_t>(current * 1000);
                    positionSec_ = 0;
                }
                anchored_ = true;
                break;
            }
            case EventKind::Exit:
                return;
        }
        lastEventMs_ = event.eventTimeMs;
    }

private:
    Track track_;
    bool pausing_ = true;
    bool anchored_ = false;
    double positionSec_ = 0;
    std::int64_t relativeTimeMs_ = 0;
    std::int64_t lastEventMs_ = 0;
    std::uint32_t appPid_ = 0;
};

}  // namespace lume::platform::windows::netease_elog
