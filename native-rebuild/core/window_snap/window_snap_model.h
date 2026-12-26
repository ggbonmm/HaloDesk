#pragma once
#include <cstddef>
#include <optional>
#include <vector>

// Window snap (窗口分屏吸附) pure logic: edge/corner zone detection, snap
// rectangle tiling, monitor choice and the policy that keeps us from fighting
// Windows' own Snap. No platform headers and no IO, so this unit builds and
// tests anywhere; the Windows engine supplies cursor/monitor rectangles in
// physical pixels (the shell is Per-Monitor-V2 DPI aware) and applies the
// result with SetWindowPos.
//
// Coordination with the system, in one paragraph: Windows already snaps a
// dragged window to the left/right half, the top (maximize) and the corners
// (quarter) when window arranging is on (SPI_GETWINARRANGING). Re-implementing
// that on top would double-trigger, so drag-snap yields entirely while the
// system feature is on; our incremental value then is the Win+Alt+arrow
// hotkeys (the system owns Win+arrow), quarter placement by hotkey, an
// optional gap, and a consistent preview. When the user has turned system
// arranging off, drag-snap takes over with preview + release-to-snap. A
// settings flag can force drag-snap even while the system feature is on, for
// users who want our preview/gap; the engine then skips windows the system
// already snapped, but a brief double preview is still possible, so it
// defaults off.
namespace lume::window_snap {

// Physical-pixel rectangle, right/bottom exclusive (Win32 RECT semantics).
struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
    bool Empty() const { return Width() <= 0 || Height() <= 0; }
    bool operator==(const Rect& other) const {
        return left == other.left && top == other.top && right == other.right &&
               bottom == other.bottom;
    }
    bool operator!=(const Rect& other) const { return !(*this == other); }
};

struct Point {
    int x = 0;
    int y = 0;
};

// One display: full bounds plus the work area (bounds minus taskbar/docked
// bars). Zones are detected against bounds (the cursor hits the physical
// edge); snap rectangles tile the work area, so a snapped window never
// slides under the taskbar.
struct MonitorArea {
    Rect bounds;
    Rect work;
};

enum class Zone {
    None,
    LeftHalf,
    RightHalf,
    // Dragging to the top edge: the engine maximizes for real (SW_MAXIMIZE)
    // rather than sizing to the work area, so restore behaves normally. The
    // preview rectangle is still the work area.
    TopMaximize,
    TopLeftQuarter,
    TopRightQuarter,
    BottomLeftQuarter,
    BottomRightQuarter,
};

struct Settings {
    // Master switch. Defaults on: with the yield-to-system policy below the
    // worst case is a few extra hotkeys, never a fight with system Snap.
    bool enabled = true;
    // Drag-to-edge preview + snap (auto-suppressed while system arranging
    // is on, unless dragSnapEvenIfSystemSnap is set).
    bool dragSnap = true;
    // Win+Alt+Left/Right/Up/Down and Win+Alt+Home/End/PgUp/PgDn quarters.
    bool hotkeys = true;
    bool dragSnapEvenIfSystemSnap = false;
    // Cursor distance from an edge, in DIP (96ths of an inch); the engine
    // scales it by the monitor's DPI. Windows itself needs the cursor to
    // touch the edge; a few DIP makes the zone easier to hit.
    int edgeThresholdDip = 6;
    // Along an edge, how far from a corner (DIP) still counts as the corner
    // quarter instead of the half/maximize.
    int cornerExtentDip = 140;
    // Inset applied to every side of a snapped rectangle, in physical
    // pixels. 0 tiles flush like the system; >0 leaves a visible margin
    // (twice this between two neighbours).
    int gapPx = 0;
    bool operator==(const Settings& other) const {
        return enabled == other.enabled && dragSnap == other.dragSnap &&
               hotkeys == other.hotkeys &&
               dragSnapEvenIfSystemSnap == other.dragSnapEvenIfSystemSnap &&
               edgeThresholdDip == other.edgeThresholdDip &&
               cornerExtentDip == other.cornerExtentDip && gapPx == other.gapPx;
    }
};

// Clamps hand-edited/corrupt values into ranges that stay usable.
Settings SanitizeSettings(Settings settings);

// DIP -> physical pixels for a monitor DPI (96 = 100%). Rounds to nearest,
// never below 1 for a positive input.
int ScaleDip(int dip, unsigned dpi);

// Index of the monitor whose bounds contain the point; when the point is in
// a gap between displays (staggered layouts) the nearest bounds win. Empty
// list yields nullopt.
std::optional<std::size_t> MonitorForPoint(Point point,
                                           const std::vector<MonitorArea>& monitors);

// Zone for a cursor on `monitor`. thresholdPx/cornerExtentPx are physical
// pixels (already DPI-scaled by the caller). Corner quarters win over the
// half/maximize when the cursor is near a corner along either edge. The
// bottom edge alone is not a zone (the taskbar lives there); only its
// corners are.
Zone ZoneForCursor(Point cursor, const MonitorArea& monitor, int thresholdPx,
                   int cornerExtentPx);

// True when the edge a zone hangs on is shared with another monitor, i.e.
// the cursor can cross it while dragging between displays. The engine
// requires a short dwell there before arming, so merely carrying a window
// across displays does not flash the preview; outer edges arm immediately.
bool ZoneEdgeIsShared(Zone zone, std::size_t monitorIndex,
                      const std::vector<MonitorArea>& monitors);

// Rectangle a zone occupies inside a work area. Halves/quarters split at the
// midpoint so neighbours tile exactly even for odd sizes (the right/bottom
// piece takes the extra pixel). TopMaximize yields the whole work area.
// Zone::None yields an empty rect. gapPx insets every side, clamped so the
// result never inverts.
Rect SnapRect(Zone zone, const Rect& work, int gapPx);

// Invisible resize-frame compensation: GetWindowRect includes a few pixels
// of invisible border that the DWM extended frame bounds exclude. Expanding
// the target by those insets makes the *visible* frame land exactly on the
// snap rectangle, matching how system Snap tiles.
struct FrameInsets {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};
Rect ExpandForFrame(const Rect& target, const FrameInsets& insets);

// Policy gate for one drag sample: applies the master/drag switches and the
// yield-to-system rule. `systemSnapOn` is the SPI_GETWINARRANGING result
// (the engine treats "unknown" as on, the safe side).
Zone DecideDragZone(Zone detected, const Settings& settings, bool systemSnapOn);

// True when a window already sits (within tolerancePx on every side) where
// the zone would put it, e.g. because system Snap got there first in forced
// mode. The engine then leaves it alone instead of re-applying.
bool AlreadySnapped(const Rect& window, const Rect& target, int tolerancePx);

// Hotkey actions. Virtual-key codes are the Win32 values, spelled out here
// so the mapping stays platform-free and testable.
inline constexpr unsigned kVkLeft = 0x25;
inline constexpr unsigned kVkUp = 0x26;
inline constexpr unsigned kVkRight = 0x27;
inline constexpr unsigned kVkDown = 0x28;
inline constexpr unsigned kVkPrior = 0x21;  // PgUp
inline constexpr unsigned kVkNext = 0x22;   // PgDn
inline constexpr unsigned kVkEnd = 0x23;
inline constexpr unsigned kVkHome = 0x24;

enum class HotkeyAction {
    None,
    SnapLeftHalf,
    SnapRightHalf,
    Maximize,
    // Restore the rectangle the window had before we snapped it (or
    // un-maximize); never minimizes.
    Restore,
    SnapTopLeftQuarter,
    SnapTopRightQuarter,
    SnapBottomLeftQuarter,
    SnapBottomRightQuarter,
};

HotkeyAction ActionForHotkey(unsigned virtualKey);
// Zone a hotkey action snaps to; Restore/None yield Zone::None.
Zone ZoneForAction(HotkeyAction action);

}  // namespace lume::window_snap
