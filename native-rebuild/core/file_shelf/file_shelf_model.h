#pragma once
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// File shelf (文件暂存架) pure logic: the staged-path list, its de-duplication,
// missing-file bookkeeping and its on-disk text format. No file IO and no
// platform headers here, so this unit builds and tests anywhere; the Windows
// window supplies existence checks and reads/writes the serialized text.
// Paths are UTF-8 strings, stored exactly as dropped (only the comparison
// key is normalized).
namespace lume::file_shelf {

inline constexpr std::size_t kMaxItems = 512;
inline constexpr std::size_t kMaxPathBytes = 64 * 1024;

struct Item {
    std::string path;
    // False once the file is known to be gone; the item stays listed (marked
    // 已失效 in the UI) until removed or pruned, and is never dragged out.
    bool exists = true;
    bool operator==(const Item& other) const { return path == other.path && exists == other.exists; }
};

struct State {
    // The settings switch; on unless the user turned the shelf off.
    bool enabled = true;
    std::vector<Item> items;
    bool operator==(const State& other) const { return enabled == other.enabled && items == other.items; }
};

// Comparison key for de-duplication: '/' becomes '\', repeated separators
// collapse (a leading UNC "\\" is kept), a trailing separator is dropped
// except on a drive root ("C:\"), surrounding blanks are trimmed and ASCII
// letters fold to lower case (Windows paths are case-insensitive; non-ASCII
// UTF-8 bytes pass through unchanged).
std::string NormalizeKey(std::string_view path);

// Last path component for display; a drive root or UNC share shows itself.
std::string DisplayName(std::string_view path);

class Shelf {
public:
    Shelf() = default;
    explicit Shelf(State state);

    const State& state() const { return state_; }
    bool enabled() const { return state_.enabled; }
    // Returns true when the switch actually changed.
    bool SetEnabled(bool enabled);
    std::size_t size() const { return state_.items.size(); }
    bool empty() const { return state_.items.empty(); }
    bool Contains(std::string_view path) const;

    // Stages paths that are not already listed (by NormalizeKey), in order,
    // up to kMaxItems. Empty/overlong paths are skipped. `exists` (when
    // given) stamps each new item; without it items start out existing.
    // Returns how many items were added.
    std::size_t Add(const std::vector<std::string>& paths,
                    const std::function<bool(const std::string&)>& exists = {});

    bool RemoveAt(std::size_t index);
    bool Remove(std::string_view path);
    // Returns how many items were removed.
    std::size_t Clear();
    std::size_t PruneMissing();

    // Re-stamps every item from `exists`; returns how many flags flipped.
    std::size_t RefreshExists(const std::function<bool(const std::string&)>& exists);

    // Paths safe to hand to a drag source: the given row indices (or every
    // row when `indices` is empty), existing items only, in list order,
    // de-duplicated.
    std::vector<std::string> DragPaths(const std::vector<std::size_t>& indices = {}) const;

private:
    State state_;
};

// Persistence format (UTF-8 text, LF lines):
//   HaloDeskFileShelf/1
//   enabled=1
//   item=<path with \\, \n, \r, \t escaped>
// Deserialize is tolerant of unknown/malformed lines after a valid header
// (they are skipped) and de-duplicates items; a missing/foreign header
// yields nullopt so a corrupt or unrelated file never wipes the shelf.
std::string Serialize(const State& state);
std::optional<State> Deserialize(std::string_view text);

}  // namespace lume::file_shelf
