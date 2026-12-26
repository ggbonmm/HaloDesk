#pragma once
#include "platform/windows/dynamic_island/external_media_playback_intent.h"
#include <cstddef>
#include <optional>
#include <vector>

namespace lume::platform::windows {
struct SystemMediaChoice {
    ExternalMediaTarget target;
    bool current = false, playing = false;
};
inline bool SystemMediaFresh(std::uint64_t readAt, std::uint64_t now) {
    return readAt != 0 && now >= readAt && now - readAt <= 3000;
}
inline std::optional<std::size_t> UniqueSystemMediaTarget(
    const std::vector<SystemMediaChoice>& choices, const ExternalMediaTarget& target) {
    if (!target.Valid()) return {};
    std::optional<std::size_t> result;
    for (std::size_t i = 0; i < choices.size(); ++i) {
        if (choices[i].target != target) continue;
        if (result) return {}; // ambiguous: same app/track reported by multiple objects
        result = i;
    }
    return result;
}
inline std::optional<std::size_t> SelectSystemMedia(
    const std::vector<SystemMediaChoice>& choices,
    const std::optional<ExternalMediaTarget>& previous = {}) {
    // Mirror Windows's current valid session first. If it is missing/bad,
    // prefer actual playback and retain the previous valid choice within tier.
    for (std::size_t i = 0; i < choices.size(); ++i)
        if (choices[i].target.Valid() && choices[i].current) return i;
    for (const bool playing : {true, false}) {
        if (previous) {
            const auto match = UniqueSystemMediaTarget(choices, *previous);
            if (match && choices[*match].playing == playing) return match;
        }
        for (std::size_t i = 0; i < choices.size(); ++i)
            if (choices[i].target.Valid() && choices[i].playing == playing) return i;
    }
    return {};
}
}
