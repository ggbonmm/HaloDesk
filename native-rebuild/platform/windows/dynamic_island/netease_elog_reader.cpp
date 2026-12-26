#include "platform/windows/dynamic_island/netease_elog_reader.h"
#include "platform/windows/dynamic_island/netease_elog.h"
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace lume::platform::windows {
namespace {
std::wstring Wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
        static_cast<int>(utf8.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
        out.data(), count);
    return out;
}
std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
bool CloudMusicRunning() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{sizeof(entry)};
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"cloudmusic.exe") == 0) { found = true; break; }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}
std::wstring ElogPath() {
    wchar_t local[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    return std::wstring(local) + L"\\NetEase\\CloudMusic\\cloudmusic.elog";
}
}  // namespace

struct NeteaseElogReader::Impl {
    std::wstring path = ElogPath();
    netease_elog::State state;
    std::uint64_t offset = 0;
    std::string carry;  // raw bytes after the last encoded newline
    bool loaded = false;
    ULONGLONG lastPoll = 0;
    bool running = false;
    ULONGLONG lastProcessCheck = 0;

    bool ProcessRunning() {
        const ULONGLONG now = GetTickCount64();
        if (now - lastProcessCheck >= 2000) {
            lastProcessCheck = now;
            running = CloudMusicRunning();
            if (!running) { state.Reset(); loaded = false; offset = 0; carry.clear(); }
        }
        return running;
    }
    void Ingest(const std::string& raw, std::int64_t nowMs, std::int64_t uptimeMs) {
        std::string joined = carry + raw;
        const char newline = static_cast<char>(netease_elog::EncodedNewline());
        const std::size_t last = joined.rfind(newline);
        if (last == std::string::npos) {
            carry = joined.size() > 1024 * 1024
                ? joined.substr(joined.size() - 1024 * 1024) : joined;
            return;
        }
        carry = joined.substr(last + 1);
        if (carry.size() > 1024 * 1024) carry = carry.substr(carry.size() - 1024 * 1024);
        const std::string text = netease_elog::Decode(
            std::string_view(joined).substr(0, last + 1));
        std::size_t begin = 0;
        while (begin < text.size()) {
            const std::size_t end = text.find('\n', begin);
            const std::string_view line = std::string_view(text).substr(
                begin, (end == std::string::npos ? text.size() : end) - begin);
            if (const auto event = netease_elog::ParseLine(line, nowMs, uptimeMs))
                state.Apply(*event);
            if (end == std::string::npos) break;
            begin = end + 1;
        }
    }
    void Poll() {
        const ULONGLONG now = GetTickCount64();
        if (now - lastPoll < 300) return;
        lastPoll = now;
        if (path.empty() || !ProcessRunning()) return;
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) { loaded = false; return; }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) { CloseHandle(file); return; }
        const auto fileSize = static_cast<std::uint64_t>(size.QuadPart);
        // First sight (or rotation/truncation): replay only the tail; the
        // current track's events are always near the end of the log.
        constexpr std::uint64_t kTailBytes = 8ull * 1024 * 1024;
        if (!loaded || fileSize < offset) {
            state.Reset();
            carry.clear();
            offset = fileSize > kTailBytes ? fileSize - kTailBytes : 0;
            loaded = true;
        }
        if (fileSize > offset) {
            LARGE_INTEGER at{};
            at.QuadPart = static_cast<LONGLONG>(offset);
            if (SetFilePointerEx(file, at, nullptr, FILE_BEGIN)) {
                std::string raw;
                raw.resize(static_cast<std::size_t>(fileSize - offset));
                DWORD read = 0;
                if (ReadFile(file, raw.data(), static_cast<DWORD>(raw.size()), &read, nullptr) &&
                    read > 0) {
                    raw.resize(read);
                    offset += read;
                    Ingest(raw, NowMs(), static_cast<std::int64_t>(GetTickCount64()));
                }
            }
        }
        CloseHandle(file);
    }
};

NeteaseElogReader::NeteaseElogReader() : impl_(new Impl) {}
NeteaseElogReader::~NeteaseElogReader() { delete impl_; }

std::optional<dynamic_island::Media> NeteaseElogReader::Snapshot() {
    impl_->Poll();
    if (!impl_->running || !impl_->state.HasTrack()) return std::nullopt;
    const auto& track = impl_->state.CurrentTrack();
    dynamic_island::Media media;
    media.session = 0;
    media.id = "netease:" + track.songId;
    media.title = Wide(track.title);
    media.artist = Wide(track.artist);
    media.available = true;
    media.playing = impl_->state.Playing();
    media.position = impl_->state.PositionAt(NowMs());
    media.duration = track.durationSec;
    media.positionKnown = true;
    media.app = "cloudmusic.exe";
    // No artwork bytes in the log; the island shows its placeholder and
    // ExternalLyrics fills lyrics by title/artist.
    return media;
}

bool NeteaseElogReader::Control(dynamic_island::Action action) {
    WORD key = 0;
    switch (action) {
        case dynamic_island::Action::Toggle: key = VK_MEDIA_PLAY_PAUSE; break;
        case dynamic_island::Action::Next: key = VK_MEDIA_NEXT_TRACK; break;
        case dynamic_island::Action::Previous: key = VK_MEDIA_PREV_TRACK; break;
        default: return false;
    }
    // Media keys go to the system's current media target; only send them
    // while NetEase is running and is the track the island is showing.
    if (!impl_->ProcessRunning() || !impl_->state.HasTrack()) return false;
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = key;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = key;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    return SendInput(2, inputs, sizeof(INPUT)) == 2;
}
}  // namespace lume::platform::windows
