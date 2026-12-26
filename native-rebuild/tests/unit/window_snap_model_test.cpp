#include "core/window_snap/window_snap_model.h"
#include <cstdio>
#include <vector>

namespace {
int failures = 0;
void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}
using namespace lume::window_snap;

// 1920x1080 at origin, 40px taskbar at the bottom.
MonitorArea Primary() { return MonitorArea{Rect{0, 0, 1920, 1080}, Rect{0, 0, 1920, 1040}}; }
// Second display to the right, taskbar on its left edge instead.
MonitorArea Right() {
    return MonitorArea{Rect{1920, 0, 3840, 1080}, Rect{1980, 0, 3840, 1080}};
}
// Display above-left with negative coordinates (common multi-monitor layout).
MonitorArea Negative() {
    return MonitorArea{Rect{-1600, -200, 0, 700}, Rect{-1600, -200, 0, 660}};
}
}  // namespace

int main() {
    const MonitorArea primary = Primary();

    // --- Zone detection: edges, corners, threshold band ---
    Check("left edge mid-height is left half",
          ZoneForCursor({0, 500}, primary, 6, 140) == Zone::LeftHalf);
    Check("right edge mid-height is right half",
          ZoneForCursor({1919, 500}, primary, 6, 140) == Zone::RightHalf);
    Check("top edge centre maximizes",
          ZoneForCursor({960, 0}, primary, 6, 140) == Zone::TopMaximize);
    Check("bottom edge centre is no zone (taskbar)",
          ZoneForCursor({960, 1079}, primary, 6, 140) == Zone::None);
    Check("screen centre is no zone",
          ZoneForCursor({960, 500}, primary, 6, 140) == Zone::None);
    Check("inside threshold band still counts",
          ZoneForCursor({5, 500}, primary, 6, 140) == Zone::LeftHalf);
    Check("just outside threshold band does not",
          ZoneForCursor({6, 500}, primary, 6, 140) == Zone::None);
    Check("top-left corner is quarter",
          ZoneForCursor({0, 0}, primary, 6, 140) == Zone::TopLeftQuarter);
    Check("left edge near top is quarter, not half",
          ZoneForCursor({0, 100}, primary, 6, 140) == Zone::TopLeftQuarter);
    Check("top edge near right is quarter, not maximize",
          ZoneForCursor({1850, 0}, primary, 6, 140) == Zone::TopRightQuarter);
    Check("bottom-right corner is quarter",
          ZoneForCursor({1919, 1079}, primary, 6, 140) == Zone::BottomRightQuarter);
    Check("bottom edge near left is quarter",
          ZoneForCursor({60, 1079}, primary, 6, 140) == Zone::BottomLeftQuarter);
    Check("past corner extent falls back to half",
          ZoneForCursor({0, 200}, primary, 6, 140) == Zone::LeftHalf);
    Check("cursor beyond the monitor is no zone",
          ZoneForCursor({-40, 500}, primary, 6, 140) == Zone::None);
    Check("empty monitor is no zone",
          ZoneForCursor({0, 0}, MonitorArea{}, 6, 140) == Zone::None);
    Check("negative-coordinate monitor zones work",
          ZoneForCursor({-1600, 300}, Negative(), 6, 140) == Zone::LeftHalf &&
              ZoneForCursor({-800, -200}, Negative(), 6, 140) == Zone::TopMaximize);

    // --- Monitor choice ---
    const std::vector<MonitorArea> two{primary, Right()};
    Check("point on second monitor picks it",
          MonitorForPoint({3000, 500}, two) == std::optional<std::size_t>(1));
    Check("shared-edge column belongs to the right monitor",
          MonitorForPoint({1920, 500}, two) == std::optional<std::size_t>(1));
    Check("point in a layout gap picks the nearest monitor",
          MonitorForPoint({960, 1400}, two) == std::optional<std::size_t>(0));
    Check("no monitors yields nullopt", !MonitorForPoint({0, 0}, {}).has_value());

    // --- Shared-edge (dwell) detection ---
    Check("left half of left monitor is an outer edge",
          !ZoneEdgeIsShared(Zone::LeftHalf, 0, two));
    Check("right half of left monitor is shared",
          ZoneEdgeIsShared(Zone::RightHalf, 0, two));
    Check("left half of right monitor is shared",
          ZoneEdgeIsShared(Zone::LeftHalf, 1, two));
    Check("top maximize with nothing above is outer",
          !ZoneEdgeIsShared(Zone::TopMaximize, 0, two));
    Check("corner touching a shared side counts as shared",
          ZoneEdgeIsShared(Zone::TopRightQuarter, 0, two));
    Check("single monitor has no shared edges",
          !ZoneEdgeIsShared(Zone::RightHalf, 0, {primary}));
    Check("none zone / bad index are not shared",
          !ZoneEdgeIsShared(Zone::None, 0, two) && !ZoneEdgeIsShared(Zone::LeftHalf, 9, two));

    // --- Snap rectangles tile the work area ---
    const Rect work = primary.work;
    Check("left half tiles work area",
          SnapRect(Zone::LeftHalf, work, 0) == Rect{0, 0, 960, 1040});
    Check("right half tiles work area",
          SnapRect(Zone::RightHalf, work, 0) == Rect{960, 0, 1920, 1040});
    Check("maximize preview is the whole work area",
          SnapRect(Zone::TopMaximize, work, 0) == work);
    Check("quarters tile work area",
          SnapRect(Zone::TopLeftQuarter, work, 0) == Rect{0, 0, 960, 520} &&
              SnapRect(Zone::TopRightQuarter, work, 0) == Rect{960, 0, 1920, 520} &&
              SnapRect(Zone::BottomLeftQuarter, work, 0) == Rect{0, 520, 960, 1040} &&
              SnapRect(Zone::BottomRightQuarter, work, 0) == Rect{960, 520, 1920, 1040});
    Check("taskbar side is honoured (work area offset)",
          SnapRect(Zone::LeftHalf, Right().work, 0) == Rect{1980, 0, 2910, 1080});
    const Rect odd{0, 0, 1919, 1041};
    const Rect oddLeft = SnapRect(Zone::LeftHalf, odd, 0);
    const Rect oddRight = SnapRect(Zone::RightHalf, odd, 0);
    Check("odd width halves meet exactly, right takes the extra pixel",
          oddLeft.right == oddRight.left && oddLeft.Width() == 959 &&
              oddRight.Width() == 960 && oddRight.right == 1919);
    const Rect oddTop = SnapRect(Zone::TopLeftQuarter, odd, 0);
    const Rect oddBottom = SnapRect(Zone::BottomLeftQuarter, odd, 0);
    Check("odd height quarters meet exactly",
          oddTop.bottom == oddBottom.top && oddBottom.bottom == 1041);
    Check("gap insets every side",
          SnapRect(Zone::LeftHalf, work, 8) == Rect{8, 8, 952, 1032});
    Check("oversized gap never inverts a small work area",
          !SnapRect(Zone::LeftHalf, Rect{0, 0, 30, 20}, 32).Empty());
    Check("none zone / empty work yields empty rect",
          SnapRect(Zone::None, work, 0).Empty() &&
              SnapRect(Zone::LeftHalf, Rect{}, 0).Empty());
    Check("negative work area halves keep coordinates",
          SnapRect(Zone::RightHalf, Negative().work, 0) == Rect{-800, -200, 0, 660});

    // --- Frame compensation / already-snapped ---
    Check("frame insets expand the target outwards",
          ExpandForFrame(Rect{0, 0, 960, 1040}, FrameInsets{7, 0, 7, 7}) ==
              Rect{-7, 0, 967, 1047});
    Check("negative insets are ignored",
          ExpandForFrame(Rect{0, 0, 960, 1040}, FrameInsets{-3, -1, 0, 0}) ==
              Rect{0, 0, 960, 1040});
    Check("already snapped within tolerance",
          AlreadySnapped(Rect{-7, 0, 967, 1047}, Rect{-7, 0, 967, 1047}, 2) &&
              AlreadySnapped(Rect{-5, 1, 965, 1045}, Rect{-7, 0, 967, 1047}, 2));
    Check("not already snapped outside tolerance",
          !AlreadySnapped(Rect{0, 0, 900, 1040}, Rect{0, 0, 960, 1040}, 2));
    Check("empty rects are never already snapped",
          !AlreadySnapped(Rect{}, Rect{0, 0, 960, 1040}, 2));

    // --- Policy: yield to system Snap ---
    Settings settings;
    Check("defaults: on, drag+hotkeys on, no forcing past system snap",
          settings.enabled && settings.dragSnap && settings.hotkeys &&
              !settings.dragSnapEvenIfSystemSnap && settings.gapPx == 0);
    Check("system snap on suppresses drag zones",
          DecideDragZone(Zone::LeftHalf, settings, true) == Zone::None &&
              DecideDragZone(Zone::TopMaximize, settings, true) == Zone::None &&
              DecideDragZone(Zone::TopLeftQuarter, settings, true) == Zone::None);
    Check("system snap off lets drag zones through",
          DecideDragZone(Zone::LeftHalf, settings, false) == Zone::LeftHalf &&
              DecideDragZone(Zone::BottomRightQuarter, settings, false) ==
                  Zone::BottomRightQuarter);
    Settings forced = settings;
    forced.dragSnapEvenIfSystemSnap = true;
    Check("forced mode drags even with system snap on",
          DecideDragZone(Zone::RightHalf, forced, true) == Zone::RightHalf);
    Settings off = settings;
    off.enabled = false;
    Check("master switch off suppresses everything",
          DecideDragZone(Zone::LeftHalf, off, false) == Zone::None);
    Settings noDrag = settings;
    noDrag.dragSnap = false;
    Check("drag switch off suppresses drag but is separate from hotkeys",
          DecideDragZone(Zone::LeftHalf, noDrag, false) == Zone::None && noDrag.hotkeys);

    // --- Settings sanitizing / DPI scaling ---
    Settings wild;
    wild.edgeThresholdDip = 500;
    wild.cornerExtentDip = 1;
    wild.gapPx = -4;
    const Settings sane = SanitizeSettings(wild);
    Check("sanitize clamps wild values",
          sane.edgeThresholdDip == 32 && sane.cornerExtentDip == 24 && sane.gapPx == 0);
    Check("sanitize keeps defaults untouched", SanitizeSettings(Settings{}) == Settings{});
    Check("DIP scaling at 100/150/200%",
          ScaleDip(6, 96) == 6 && ScaleDip(6, 144) == 9 && ScaleDip(6, 192) == 12);
    Check("DIP scaling rounds and never returns 0 for positive input",
          ScaleDip(1, 120) == 1 && ScaleDip(140, 144) == 210);
    Check("DIP scaling of zero/negative and unknown DPI",
          ScaleDip(0, 144) == 0 && ScaleDip(-5, 144) == 0 && ScaleDip(6, 0) == 6);

    // --- Hotkey mapping ---
    Check("arrow hotkeys map to half/maximize/restore",
          ActionForHotkey(kVkLeft) == HotkeyAction::SnapLeftHalf &&
              ActionForHotkey(kVkRight) == HotkeyAction::SnapRightHalf &&
              ActionForHotkey(kVkUp) == HotkeyAction::Maximize &&
              ActionForHotkey(kVkDown) == HotkeyAction::Restore);
    Check("corner hotkeys map to quarters",
          ActionForHotkey(kVkHome) == HotkeyAction::SnapTopLeftQuarter &&
              ActionForHotkey(kVkPrior) == HotkeyAction::SnapTopRightQuarter &&
              ActionForHotkey(kVkEnd) == HotkeyAction::SnapBottomLeftQuarter &&
              ActionForHotkey(kVkNext) == HotkeyAction::SnapBottomRightQuarter);
    Check("unrelated keys map to none", ActionForHotkey('A') == HotkeyAction::None);
    Check("actions map back to zones, restore has none",
          ZoneForAction(HotkeyAction::SnapLeftHalf) == Zone::LeftHalf &&
              ZoneForAction(HotkeyAction::Maximize) == Zone::TopMaximize &&
              ZoneForAction(HotkeyAction::Restore) == Zone::None &&
              ZoneForAction(HotkeyAction::None) == Zone::None);

    std::printf("%s (%d failures)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
