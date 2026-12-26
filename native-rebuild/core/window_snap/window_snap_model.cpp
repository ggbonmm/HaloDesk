#include "core/window_snap/window_snap_model.h"

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace lume::window_snap {
namespace {

int Clamp(int value, int low, int high) { return std::max(low, std::min(value, high)); }

bool Contains(const Rect& rect, Point point) {
    return point.x >= rect.left && point.x < rect.right && point.y >= rect.top &&
           point.y < rect.bottom;
}

// Squared distance from a point to a rectangle (0 inside). 64-bit so large
// virtual desktops cannot overflow.
long long DistanceSquared(const Rect& rect, Point point) {
    const long long dx = point.x < rect.left    ? rect.left - point.x
                         : point.x >= rect.right ? point.x - (rect.right - 1)
                                                  : 0;
    const long long dy = point.y < rect.top      ? rect.top - point.y
                         : point.y >= rect.bottom ? point.y - (rect.bottom - 1)
                                                   : 0;
    return dx * dx + dy * dy;
}

Rect Inset(Rect rect, int gapPx) {
    if (gapPx <= 0 || rect.Empty()) return rect;
    // Never inset past the middle: a huge gap on a small work area would
    // otherwise invert the rectangle.
    const int gx = std::min(gapPx, std::max(0, (rect.Width() - 1) / 2));
    const int gy = std::min(gapPx, std::max(0, (rect.Height() - 1) / 2));
    rect.left += gx;
    rect.right -= gx;
    rect.top += gy;
    rect.bottom -= gy;
    return rect;
}

}  // namespace

Settings SanitizeSettings(Settings settings) {
    settings.edgeThresholdDip = Clamp(settings.edgeThresholdDip, 1, 32);
    settings.cornerExtentDip = Clamp(settings.cornerExtentDip, 24, 480);
    settings.gapPx = Clamp(settings.gapPx, 0, 32);
    return settings;
}

int ScaleDip(int dip, unsigned dpi) {
    if (dip <= 0) return 0;
    if (dpi == 0) dpi = 96;
    const long long scaled = (static_cast<long long>(dip) * dpi + 48) / 96;
    return static_cast<int>(std::max<long long>(1, scaled));
}

std::optional<std::size_t> MonitorForPoint(Point point,
                                           const std::vector<MonitorArea>& monitors) {
    std::optional<std::size_t> best;
    long long bestDistance = std::numeric_limits<long long>::max();
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        if (Contains(monitors[i].bounds, point)) return i;
        const long long distance = DistanceSquared(monitors[i].bounds, point);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = i;
        }
    }
    return best;
}

Zone ZoneForCursor(Point cursor, const MonitorArea& monitor, int thresholdPx,
                   int cornerExtentPx) {
    const Rect& b = monitor.bounds;
    if (b.Empty()) return Zone::None;
    const int threshold = std::max(1, thresholdPx);
    const int corner = std::max(threshold, cornerExtentPx);
    // The cursor belongs to this monitor (or is clamped onto its edge while
    // pushing against an outer boundary); allow the threshold band just
    // outside the bounds so an edge-hugging cursor still counts.
    if (cursor.x < b.left - threshold || cursor.x > b.right - 1 + threshold ||
        cursor.y < b.top - threshold || cursor.y > b.bottom - 1 + threshold) {
        return Zone::None;
    }
    const bool atLeft = cursor.x <= b.left + threshold - 1;
    const bool atRight = cursor.x >= b.right - threshold;
    const bool atTop = cursor.y <= b.top + threshold - 1;
    const bool atBottom = cursor.y >= b.bottom - threshold;
    const bool nearLeft = cursor.x <= b.left + corner - 1;
    const bool nearRight = cursor.x >= b.right - corner;
    const bool nearTop = cursor.y <= b.top + corner - 1;
    const bool nearBottom = cursor.y >= b.bottom - corner;

    // Corners first: near a corner along either adjoining edge.
    if ((atLeft && nearTop) || (atTop && nearLeft)) return Zone::TopLeftQuarter;
    if ((atRight && nearTop) || (atTop && nearRight)) return Zone::TopRightQuarter;
    if ((atLeft && nearBottom) || (atBottom && nearLeft)) return Zone::BottomLeftQuarter;
    if ((atRight && nearBottom) || (atBottom && nearRight)) return Zone::BottomRightQuarter;
    if (atLeft) return Zone::LeftHalf;
    if (atRight) return Zone::RightHalf;
    if (atTop) return Zone::TopMaximize;
    return Zone::None;
}

bool ZoneEdgeIsShared(Zone zone, std::size_t monitorIndex,
                      const std::vector<MonitorArea>& monitors) {
    if (zone == Zone::None || monitorIndex >= monitors.size()) return false;
    const Rect& b = monitors[monitorIndex].bounds;
    // Which sides the zone hangs on; a corner is shared when either of its
    // sides touches another display (crossing either way passes through it).
    const bool left = zone == Zone::LeftHalf || zone == Zone::TopLeftQuarter ||
                      zone == Zone::BottomLeftQuarter;
    const bool right = zone == Zone::RightHalf || zone == Zone::TopRightQuarter ||
                       zone == Zone::BottomRightQuarter;
    const bool top = zone == Zone::TopMaximize || zone == Zone::TopLeftQuarter ||
                     zone == Zone::TopRightQuarter;
    const bool bottom = zone == Zone::BottomLeftQuarter || zone == Zone::BottomRightQuarter;
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        if (i == monitorIndex) continue;
        const Rect& o = monitors[i].bounds;
        const bool verticalOverlap = o.top < b.bottom && b.top < o.bottom;
        const bool horizontalOverlap = o.left < b.right && b.left < o.right;
        if (left && o.right == b.left && verticalOverlap) return true;
        if (right && o.left == b.right && verticalOverlap) return true;
        if (top && o.bottom == b.top && horizontalOverlap) return true;
        if (bottom && o.top == b.bottom && horizontalOverlap) return true;
    }
    return false;
}

Rect SnapRect(Zone zone, const Rect& work, int gapPx) {
    if (work.Empty() || zone == Zone::None) return Rect{};
    const int midX = work.left + work.Width() / 2;
    const int midY = work.top + work.Height() / 2;
    Rect rect = work;
    switch (zone) {
        case Zone::LeftHalf: rect.right = midX; break;
        case Zone::RightHalf: rect.left = midX; break;
        case Zone::TopMaximize: break;
        case Zone::TopLeftQuarter: rect.right = midX; rect.bottom = midY; break;
        case Zone::TopRightQuarter: rect.left = midX; rect.bottom = midY; break;
        case Zone::BottomLeftQuarter: rect.right = midX; rect.top = midY; break;
        case Zone::BottomRightQuarter: rect.left = midX; rect.top = midY; break;
        case Zone::None: return Rect{};
    }
    return Inset(rect, gapPx);
}

Rect ExpandForFrame(const Rect& target, const FrameInsets& insets) {
    Rect rect = target;
    rect.left -= std::max(0, insets.left);
    rect.top -= std::max(0, insets.top);
    rect.right += std::max(0, insets.right);
    rect.bottom += std::max(0, insets.bottom);
    return rect;
}

Zone DecideDragZone(Zone detected, const Settings& settings, bool systemSnapOn) {
    if (!settings.enabled || !settings.dragSnap) return Zone::None;
    // Yield to Windows Snap: it already covers every drag zone, and two
    // previews/applies on one release would fight. Hotkeys are unaffected.
    if (systemSnapOn && !settings.dragSnapEvenIfSystemSnap) return Zone::None;
    return detected;
}

bool AlreadySnapped(const Rect& window, const Rect& target, int tolerancePx) {
    if (window.Empty() || target.Empty()) return false;
    const int tolerance = std::max(0, tolerancePx);
    return std::abs(window.left - target.left) <= tolerance &&
           std::abs(window.top - target.top) <= tolerance &&
           std::abs(window.right - target.right) <= tolerance &&
           std::abs(window.bottom - target.bottom) <= tolerance;
}

HotkeyAction ActionForHotkey(unsigned virtualKey) {
    switch (virtualKey) {
        case kVkLeft: return HotkeyAction::SnapLeftHalf;
        case kVkRight: return HotkeyAction::SnapRightHalf;
        case kVkUp: return HotkeyAction::Maximize;
        case kVkDown: return HotkeyAction::Restore;
        case kVkHome: return HotkeyAction::SnapTopLeftQuarter;
        case kVkPrior: return HotkeyAction::SnapTopRightQuarter;
        case kVkEnd: return HotkeyAction::SnapBottomLeftQuarter;
        case kVkNext: return HotkeyAction::SnapBottomRightQuarter;
        default: return HotkeyAction::None;
    }
}

Zone ZoneForAction(HotkeyAction action) {
    switch (action) {
        case HotkeyAction::SnapLeftHalf: return Zone::LeftHalf;
        case HotkeyAction::SnapRightHalf: return Zone::RightHalf;
        case HotkeyAction::Maximize: return Zone::TopMaximize;
        case HotkeyAction::SnapTopLeftQuarter: return Zone::TopLeftQuarter;
        case HotkeyAction::SnapTopRightQuarter: return Zone::TopRightQuarter;
        case HotkeyAction::SnapBottomLeftQuarter: return Zone::BottomLeftQuarter;
        case HotkeyAction::SnapBottomRightQuarter: return Zone::BottomRightQuarter;
        case HotkeyAction::Restore:
        case HotkeyAction::None: return Zone::None;
    }
    return Zone::None;
}

}  // namespace lume::window_snap
