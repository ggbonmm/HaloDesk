#include "platform/windows/dynamic_island/system_media_session.h"
#include "platform/windows/dynamic_island/external_media_playback_intent.h"
#include "platform/windows/dynamic_island/system_media_selection.h"
#include "platform/windows/dynamic_island/media_timeline.h"
#include <windows.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <wincrypt.h>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lume::platform::windows {
namespace {
using namespace winrt::Windows::Media::Control;
std::wstring Safe(winrt::hstring value) { return value.c_str() ? std::wstring(value.c_str()) : std::wstring{}; }
using winrt::Windows::Foundation::AsyncStatus;
template<class Async> bool Ready(const Async& async, ULONGLONG timeout = 300) {
    // Keep an unresponsive publisher from indefinitely blocking the other sessions.
    const auto deadline = GetTickCount64() + timeout;
    while (async.Status() == AsyncStatus::Started && GetTickCount64() < deadline) Sleep(10);
    if (async.Status() == AsyncStatus::Completed) return true;
    if (async.Status() == AsyncStatus::Started) async.Cancel();
    return false;
}
std::string TrackId(std::uint64_t session, const std::wstring& title,
                    const std::wstring& artist, const std::wstring& album) {
    // Length-delimited fields avoid conflating titles containing separators.
    const auto key = std::to_wstring(title.size()) + L":" + title +
        std::to_wstring(artist.size()) + L":" + artist +
        std::to_wstring(album.size()) + L":" + album;
    return "system:" + std::to_string(session) + ":" + std::to_string(std::hash<std::wstring>{}(key));
}
std::string Thumbnail(GlobalSystemMediaTransportControlsSessionMediaProperties const& properties) {
    try {
        auto reference = properties.Thumbnail();
        if (!reference) return {};
        auto open = reference.OpenReadAsync();
        if (!Ready(open)) return {};
        auto stream = open.get();
        // Some players report Size() 0 for their thumbnail stream; read in chunks.
        auto reader = winrt::Windows::Storage::Streams::DataReader(stream.GetInputStreamAt(0));
        reader.InputStreamOptions(winrt::Windows::Storage::Streams::InputStreamOptions::Partial);
        std::vector<std::uint8_t> bytes;
        for (;;) {
            auto read = reader.LoadAsync(64 * 1024);
            if (!Ready(read)) return {};
            const auto count = read.get();
            if (!count) break;
            const auto offset = bytes.size();
            if (offset + count > 2 * 1024 * 1024) return {};
            bytes.resize(offset + count);
            reader.ReadBytes(winrt::array_view<std::uint8_t>(bytes.data() + offset, bytes.data() + offset + count));
        }
        if (bytes.size() < 8) return {};
        DWORD encoded = 0;
        if (!CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                                  nullptr, &encoded))
            return {};
        std::string text(encoded, '\0');
        if (!CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                                  text.data(), &encoded))
            return {};
        text.resize(encoded);
        const bool png = bytes[0] == 0x89 && bytes[1] == 'P';
        return std::string(png ? "data:image/png;base64," : "data:image/jpeg;base64,") + text;
    } catch (...) { return {}; }
}
}  // namespace

// Windows media sessions are queried on a private MTA worker: the WinRT calls
// block, and must never stall the UI thread or a game's input.
struct SystemMediaSession::Impl {
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<dynamic_island::Media> latest;
    struct Request {
        dynamic_island::Action action = dynamic_island::Action::Toggle;
        std::optional<ExternalMediaTarget> target;
        bool playing = false;
        std::uint64_t revision = 0;
    };
    struct Candidate {
        GlobalSystemMediaTransportControlsSession session{nullptr};
        GlobalSystemMediaTransportControlsSessionMediaProperties properties{nullptr};
        dynamic_island::Media media;
    };
    std::deque<Request> controls;
    ExternalMediaPlaybackIntent playbackIntent;
    // After a control the player changes state within a few hundred ms:
    // read every 100 ms for a while so the island confirms it at once.
    ULONGLONG fastUntil = 0;
    bool stop = false, done = false;
    // Queries run only while the island asks for snapshots (it is enabled).
    ULONGLONG requested = 0;
    ULONGLONG latestAt = 0;  // when latest was read

    void Run() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        {
            GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
            std::wstring artworkKey;
            std::string artwork;
            bool hadSession = false;
            bool wasPlaying = false;
            for (;;) {
                std::deque<Request> pending;
                {
                    std::unique_lock lock(mutex);
                    const auto now = GetTickCount64();
                    const auto idle = requested == 0 || now - requested > 5000;
                    const auto interval = now < fastUntil ? std::chrono::milliseconds(100)
                        : idle ? std::chrono::milliseconds(3000)
                        : wasPlaying ? std::chrono::milliseconds(1000)
                        : hadSession ? std::chrono::milliseconds(2000)
                        : std::chrono::milliseconds(2500);
                    wake.wait_for(lock, interval, [this] { return stop || !controls.empty(); });
                    if (stop) break;
                    pending.swap(controls);
                    if (pending.empty() && GetTickCount64() - requested > 3000) {
                        latest.reset();
                        hadSession = false;
                        wasPlaying = false;
                        continue;
                    }
                }
                try {
                    if (!manager) {
                        auto request = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
                        if (Ready(request, 1000)) manager = request.get();
                    }
                    std::vector<Candidate> candidates;
                    std::vector<SystemMediaChoice> choices;
                    GlobalSystemMediaTransportControlsSession current{nullptr};
                    bool enumerationComplete = !manager;
                    bool readFailure = false;
                    if (manager) try { current = manager.GetCurrentSession(); }
                    catch (...) { readFailure = true; }
                    // First query the Windows-selected session, then enumerate other providers.
                    // A bad provider is skipped independently; no app-specific scraping.
                    auto add = [&](const auto& source, bool isCurrent) {
                        if (!source || candidates.size() >= 17) return;
                        if (std::any_of(candidates.begin(), candidates.end(), [&](const Candidate& c) {
                                return c.session == source;
                            })) return;
                        try {
                            auto candidate = Read(source);
                            if (!candidate) return;
                            choices.push_back({Target(candidate->media), isCurrent, candidate->media.playing});
                            candidates.push_back(std::move(*candidate));
                        } catch (...) { readFailure = true; /* Only this session is unavailable. */ }
                    };
                    add(current, true);
                    if (manager) try {
                        const auto sessions = manager.GetSessions();
                        enumerationComplete = sessions.Size() <= 16;
                        for (std::uint32_t i = 0; i < (std::min)(sessions.Size(), 16u); ++i) {
                            add(sessions.GetAt(i), false);
                        }
                    } catch (...) { enumerationComplete = false; }
                    std::optional<ExternalMediaTarget> previous;
                    {
                        std::lock_guard lock(mutex);
                        if (latest && latest->available && SystemMediaFresh(latestAt, GetTickCount64()))
                            previous = Target(*latest);
                    }
                    for (const auto& request : pending) {
                        if (!request.target || !enumerationComplete || readFailure) continue;
                        const auto match = UniqueSystemMediaTarget(choices, *request.target);
                        if (!match) continue;  // indistinguishable duplicate apps/tracks are not controllable
                        const auto now = GetTickCount64();
                        bool allowed = true;
                        if (request.action == dynamic_island::Action::Toggle) {
                            std::lock_guard lock(mutex);
                            allowed = playbackIntent.IsCurrent(
                                {request.revision, *request.target, request.playing}, now);
                        }
                        if (!allowed) continue;
                        try {
                            // Revalidate immediately before touching the exact session.
                            const auto actual = Read(candidates[*match].session);
                            if (actual && Target(actual->media) == *request.target)
                                Control(candidates[*match].session, request);
                        } catch (...) { /* Player rejected a stale/unavailable control. */ }
                    }
                    if (!pending.empty()) { std::lock_guard lock(mutex); fastUntil = GetTickCount64() + 1500; }
                    std::optional<dynamic_island::Media> media;
                    if (const auto chosen = SelectSystemMedia(choices, previous)) {
                        auto& candidate = candidates[*chosen];
                        // Only the selected session's artwork is read.
                        const auto key = std::wstring(candidate.media.id.begin(), candidate.media.id.end());
                        if (key != artworkKey || artwork.empty()) { artworkKey = key; artwork = Thumbnail(candidate.properties); }
                        candidate.media.artwork = artwork;
                        media = std::move(candidate.media);
                    }
                    hadSession = media && media->available;
                    wasPlaying = hadSession && media->playing;
                    std::lock_guard lock(mutex);
                    latest = std::move(media);
                    latestAt = GetTickCount64();
                    const auto target = latest && latest->available
                        ? std::optional<ExternalMediaTarget>(Target(*latest)) : std::nullopt;
                    playbackIntent.Observe(target, latest && latest->playing, latestAt);
                } catch (...) {
                    manager = nullptr;
                    hadSession = false;
                    wasPlaying = false;
                    std::lock_guard lock(mutex);
                    latest.reset();
                    playbackIntent.Observe(std::nullopt, false, GetTickCount64());
                }
            }
        }
        winrt::uninit_apartment();
    }

    static std::optional<Candidate> Read(const GlobalSystemMediaTransportControlsSession& session) {
        if (!session) return {};
        using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
        const auto status = session.GetPlaybackInfo().PlaybackStatus();
        if (status != Status::Playing && status != Status::Paused) return {};
        const auto operation = session.TryGetMediaPropertiesAsync();
        if (!Ready(operation)) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        const auto properties = operation.get();
        if (!properties) return {};
        Candidate candidate;
        candidate.session = session;
        candidate.properties = properties;
        auto& media = candidate.media;
        const auto app = Safe(session.SourceAppUserModelId());
        if (app.empty() || app.size() >= 1024) return {};
        media.session = std::hash<std::wstring>{}(app);
        if (!media.session) return {};
        {
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, app.data(), static_cast<int>(app.size()), nullptr, 0, nullptr, nullptr);
            media.app.resize(bytes > 0 ? static_cast<std::size_t>(bytes) : 0);
            if (bytes > 0)
                WideCharToMultiByte(CP_UTF8, 0, app.data(), static_cast<int>(app.size()), media.app.data(), bytes, nullptr, nullptr);
        }
        media.title = Safe(properties.Title());
        media.artist = Safe(properties.Artist());
        media.available = media.title.find_first_not_of(L" \t\r\n") != std::wstring::npos;
        if (!media.available) return {};
        media.id = TrackId(media.session, media.title, media.artist, Safe(properties.AlbumTitle()));
        media.playing = status == Status::Playing;
        // A provider may have metadata but no reliable timeline. Keep its
        // title/artist rather than losing the whole card or inventing position.
        try {
            const auto timeline = session.GetTimelineProperties();
            const auto reading = ReadMediaTimeline(
                std::chrono::duration<double>(timeline.EndTime() - timeline.StartTime()).count(),
                std::chrono::duration<double>(timeline.Position() - timeline.StartTime()).count(),
                std::chrono::duration<double>(winrt::clock::now() - timeline.LastUpdatedTime()).count(),
                timeline.LastUpdatedTime().time_since_epoch().count() > 0, media.playing);
            media.duration = reading.duration;
            media.position = reading.position;
            media.positionKnown = reading.known;
        } catch (...) { /* Position stays unknown. */ }
        return candidate;
    }

    static void Control(const GlobalSystemMediaTransportControlsSession& session, const Request& request) {
        if (!session) return;
        using dynamic_island::Action;
        const auto controls = session.GetPlaybackInfo().Controls();
        const auto perform = [&](const auto& operation) { if (Ready(operation, 1000)) (void)operation.get(); };
        if (request.action == Action::Toggle) {
            if (request.playing && controls.IsPlayEnabled()) perform(session.TryPlayAsync());
            else if (!request.playing && controls.IsPauseEnabled()) perform(session.TryPauseAsync());
        } else if (request.action == Action::Previous && controls.IsPreviousEnabled()) perform(session.TrySkipPreviousAsync());
        else if (request.action == Action::Next && controls.IsNextEnabled()) perform(session.TrySkipNextAsync());
    }

    static ExternalMediaTarget Target(const dynamic_island::Media& media) {
        return ExternalMediaTargetOf(media.session, media.id);
    }
};

SystemMediaSession::SystemMediaSession() : impl_(std::make_shared<Impl>()) {
    worker_ = std::thread([state = impl_] {
        state->Run();
        { std::lock_guard lock(state->mutex); state->done = true; }
        state->wake.notify_all();
    });
}
SystemMediaSession::~SystemMediaSession() {
    std::unique_lock lock(impl_->mutex);
    impl_->stop = true;
    impl_->wake.notify_all();
    // WinRT media calls have no timeout. If the media service hangs, leave the
    // worker (it owns its state) rather than stall exit.
    const bool finished = impl_->wake.wait_for(lock, std::chrono::milliseconds(1500), [this] { return impl_->done; });
    lock.unlock();
    if (finished) worker_.join();
    else worker_.detach();
}
std::optional<dynamic_island::Media> SystemMediaSession::Snapshot() {
    std::lock_guard lock(impl_->mutex);
    impl_->requested = GetTickCount64();
    auto media = impl_->latest;
    if (!SystemMediaFresh(impl_->latestAt, impl_->requested)) media.reset();
    const auto target = media && media->available
        ? std::optional<ExternalMediaTarget>(Impl::Target(*media)) : std::nullopt;
    impl_->playbackIntent.Observe(target, media && media->playing, impl_->requested);
    if (media && target)
        media->playing = impl_->playbackIntent.Project(*target, media->playing, impl_->requested);
    // Read up to a second ago: carry a playing position forward to now.
    if (media && media->playing && media->positionKnown)
        media->position = std::min(media->duration > 0 ? media->duration : 604800.0,
            media->position + static_cast<double>(impl_->requested - impl_->latestAt) / 1000);
    // QQ Music and the like publish no timeline: read it from their window.
    if (media && !media->positionKnown)
        if (const auto reading = position_.Read(media->app, media->title, media->playing)) {
            media->position = reading->position;
            media->duration = reading->duration;
            media->positionKnown = true;
        }
    return media;
}
void SystemMediaSession::Control(dynamic_island::Action action, const dynamic_island::Media& shown) {
    if (action != dynamic_island::Action::Previous && action != dynamic_island::Action::Next) return;
    {
        std::lock_guard lock(impl_->mutex);
        const auto target = Impl::Target(shown);
        if (impl_->stop || impl_->controls.size() >= 32 || !impl_->latest ||
            !SystemMediaFresh(impl_->latestAt, GetTickCount64()) || !target.Valid() ||
            target != Impl::Target(*impl_->latest)) return;
        impl_->controls.push_back({action, target});
    }
    impl_->wake.notify_all();
}
std::optional<dynamic_island::Media> SystemMediaSession::SetPlaying(
    std::uint64_t session, std::string_view id, bool playing) {
    std::optional<dynamic_island::Media> result;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stop || !impl_->latest || !impl_->latest->available ||
            GetTickCount64() - impl_->latestAt > 3000) return {};
        const auto target = ExternalMediaTargetOf(session, id);
        const auto observed = Impl::Target(*impl_->latest);
        if (target != observed) return {};

        impl_->controls.erase(std::remove_if(impl_->controls.begin(), impl_->controls.end(),
            [](const auto& request) { return request.target.has_value(); }), impl_->controls.end());
        if (impl_->controls.size() >= 32) return {};
        const auto now = GetTickCount64();
        const auto intent = impl_->playbackIntent.Set(target, observed, playing, now);
        if (!intent) return {};
        impl_->controls.push_back({dynamic_island::Action::Toggle, target, playing, intent->revision});
        impl_->fastUntil = now + 1500;
        impl_->requested = now;

        result = impl_->latest;
        result->playing = impl_->playbackIntent.Project(target, result->playing, impl_->requested);
    }
    impl_->wake.notify_all();
    return result;
}
}
