#include "apps/shell/window_snap_session.h"
#include "vendor/nlohmann/json.hpp"
#include <filesystem>
#include <fstream>
#include <utility>

namespace lume::shell {
namespace {
using Json = nlohmann::json;
constexpr std::size_t MaxPreferencesBytes = 4096;
}  // namespace

WindowSnapSession::WindowSnapSession(HINSTANCE instance, std::string preferencesPath,
                                     bool verification)
    : preferencesPath_(std::move(preferencesPath)),
      verification_(verification),
      engine_(instance) {
    Load();
    engine_.SetSettings(settings_);
}

WindowSnapSession::~WindowSnapSession() { Shutdown(); }

void WindowSnapSession::Load() {
    if (preferencesPath_.empty()) return;
    std::ifstream input(std::filesystem::u8path(preferencesPath_), std::ios::binary);
    if (!input) return;
    const std::string data((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    if (data.size() > MaxPreferencesBytes) return;
    const auto value = Json::parse(data, nullptr, false);
    if (!value.is_object() || value.value("version", 0) != 1) return;
    window_snap::Settings next;
    next.enabled = value.value("enabled", next.enabled);
    next.dragSnap = value.value("dragSnap", next.dragSnap);
    next.hotkeys = value.value("hotkeys", next.hotkeys);
    next.dragSnapEvenIfSystemSnap =
        value.value("dragSnapEvenIfSystemSnap", next.dragSnapEvenIfSystemSnap);
    next.edgeThresholdDip = value.value("edgeThresholdDip", next.edgeThresholdDip);
    next.cornerExtentDip = value.value("cornerExtentDip", next.cornerExtentDip);
    next.gapPx = value.value("gapPx", next.gapPx);
    settings_ = window_snap::SanitizeSettings(next);
}

bool WindowSnapSession::Save() const {
    if (preferencesPath_.empty()) return false;
    const Json value{{"version", 1},
                     {"enabled", settings_.enabled},
                     {"dragSnap", settings_.dragSnap},
                     {"hotkeys", settings_.hotkeys},
                     {"dragSnapEvenIfSystemSnap", settings_.dragSnapEvenIfSystemSnap},
                     {"edgeThresholdDip", settings_.edgeThresholdDip},
                     {"cornerExtentDip", settings_.cornerExtentDip},
                     {"gapPx", settings_.gapPx}};
    const auto path = std::filesystem::u8path(preferencesPath_);
    const auto temporary = path.wstring() + L".tmp";
    {
        std::ofstream output(std::filesystem::path(temporary),
                             std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output << value.dump();
        output.flush();
        if (!output) return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return false;
    }
    return true;
}

void WindowSnapSession::Restore() {
    if (verification_) return;
    engine_.Start();
}

bool WindowSnapSession::Shutdown() {
    engine_.Stop();
    return true;
}

void WindowSnapSession::SetSettings(window_snap::Settings settings) {
    settings_ = window_snap::SanitizeSettings(settings);
    Save();
    if (!verification_) engine_.SetSettings(settings_);
}

void WindowSnapSession::SetEnabled(bool enabled) {
    if (settings_.enabled == enabled) return;
    window_snap::Settings next = settings_;
    next.enabled = enabled;
    SetSettings(next);
}
}  // namespace lume::shell
