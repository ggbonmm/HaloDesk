#pragma once
#include "core/screenshot/editor_model.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>

namespace lume::screenshot {
// Pinned screenshots ("贴图") stay on the desktop above other windows. The
// caps bound how much uncompressed image memory a forgotten set of pins can
// hold; they match the limits the editor enforced before this model existed.
inline constexpr std::size_t MaxPins = 12;
inline constexpr std::size_t MaxPinPixels = 64u * 1024u * 1024u;
inline constexpr double MinPinZoom = 0.1;
inline constexpr double MaxPinZoom = 4.0;
// A pin smaller than this on either side is hard to grab or close.
inline constexpr int MinPinSide = 16;

// Bookkeeping for the live pins: identity, count and total pixel budget.
// Ids are monotonic and never reused, so a late close notification for an
// already-removed pin can never release a newer pin's budget.
class PinRegistry {
public:
    // Returns the new pin id, or nothing when the pin is empty, the pin
    // count is at the cap, or the pixel budget would be exceeded.
    std::optional<std::uint64_t> Add(std::size_t pixels) {
        if (pixels == 0 || pins_.size() >= MaxPins || pixels > MaxPinPixels - totalPixels_)
            return std::nullopt;
        const std::uint64_t id = nextId_++;
        pins_.emplace(id, pixels);
        totalPixels_ += pixels;
        return id;
    }
    bool Remove(std::uint64_t id) {
        const auto found = pins_.find(id);
        if (found == pins_.end()) return false;
        totalPixels_ -= found->second;
        pins_.erase(found);
        return true;
    }
    bool Contains(std::uint64_t id) const { return pins_.count(id) != 0; }
    std::size_t Count() const { return pins_.size(); }
    std::size_t TotalPixels() const { return totalPixels_; }
    bool Full() const { return pins_.size() >= MaxPins; }
    void Clear() {
        pins_.clear();
        totalPixels_ = 0;
    }

private:
    std::map<std::uint64_t, std::size_t> pins_;
    std::size_t totalPixels_ = 0;
    std::uint64_t nextId_ = 1;
};

inline double ClampPinZoom(double zoom) {
    if (!std::isfinite(zoom) || zoom <= 0) return 1.0;
    return std::clamp(zoom, MinPinZoom, MaxPinZoom);
}

// One standard wheel notch (120 units) scales by 1.1; fractional deltas from
// precision touchpads scale proportionally instead of jumping a whole step.
inline double WheelPinZoom(double zoom, int wheelDelta) {
    if (wheelDelta == 0) return ClampPinZoom(zoom);
    const double notches = static_cast<double>(wheelDelta) / 120.0;
    return ClampPinZoom(ClampPinZoom(zoom) * std::pow(1.1, notches));
}

struct PinSize {
    int width = 0, height = 0;
    bool operator==(const PinSize& other) const {
        return width == other.width && height == other.height;
    }
};

inline PinSize ScaledPinSize(int imageWidth, int imageHeight, double zoom) {
    if (imageWidth <= 0 || imageHeight <= 0) return {};
    const double scale = ClampPinZoom(zoom);
    return {std::max(MinPinSide, static_cast<int>(std::lround(imageWidth * scale))),
            std::max(MinPinSide, static_cast<int>(std::lround(imageHeight * scale)))};
}

// Window rectangle after zooming, keeping the image point under the cursor
// (anchor, in current window coordinates) under the cursor. Without this a
// zoomed pin grows away from its top-left corner and the detail the user was
// looking at slides out from under the pointer.
inline Rect ZoomedPinRect(Rect current, int imageWidth, int imageHeight, double zoom,
                          Point anchor) {
    const PinSize size = ScaledPinSize(imageWidth, imageHeight, zoom);
    if (size.width <= 0 || current.Width() <= 0 || current.Height() <= 0) return current;
    const double fractionX =
        std::clamp(static_cast<double>(anchor.x) / current.Width(), 0.0, 1.0);
    const double fractionY =
        std::clamp(static_cast<double>(anchor.y) / current.Height(), 0.0, 1.0);
    const int left = current.left + anchor.x -
                     static_cast<int>(std::lround(fractionX * size.width));
    const int top = current.top + anchor.y -
                    static_cast<int>(std::lround(fractionY * size.height));
    return {left, top, left + size.width, top + size.height};
}
}
