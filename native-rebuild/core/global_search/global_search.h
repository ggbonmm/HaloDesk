#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Platform-independent core of the global quick-search launcher: the index
// model, fuzzy matching/ranking, deduplication, the on-disk cache codec and
// hotkey comparison. Everything here is a pure function over UTF-8 strings so
// it can be unit-tested without Windows; the Win32 window and the filesystem
// scan live in platform/windows/global_search.
namespace lume::global_search {

enum class Kind { Application, Folder, File };

struct Entry {
    std::string name;  // display name, UTF-8 (shortcut extension already stripped)
    std::string path;  // full path to open, UTF-8
    Kind kind = Kind::File;
    std::int64_t modified = 0;  // unix seconds, 0 when unknown
    int useCount = 0;           // launches through this search box
    bool operator==(const Entry& other) const {
        return name == other.name && path == other.path && kind == other.kind &&
               modified == other.modified && useCount == other.useCount;
    }
};

// Lowercases ASCII, folds full-width ASCII to half-width and drops separators
// (space, '-', '_', '.', '/', '\\') so "Visual Studio", "visual-studio" and
// "visualstudio" share one key. Non-ASCII code points pass through unchanged.
std::string NormalizeKey(std::string_view text);

// Identity of a path for deduplication: slash-unified, ASCII-lowercased and
// without a trailing slash (a drive root keeps its slash).
std::string PathKey(std::string_view path);

// Display name for an indexed path: the final component, with the extension
// stripped for application shortcuts (.lnk/.url) and executables.
std::string DisplayNameFromPath(std::string_view path, Kind kind);

// Lowercased extension without the dot, "" when there is none.
std::string ExtensionOf(std::string_view path);

// True for names the indexer should never surface: shell bookkeeping files,
// Office lock files and in-progress downloads.
bool IsIndexNoiseName(std::string_view fileName);

// Score of one entry for a query, or nothing when it does not match. Higher
// is better. An empty query matches everything and ranks by use count, then
// recency, then kind (applications first) so the box opens on useful rows.
std::optional<int> Score(std::string_view query, const Entry& entry);

// Indices into `entries`, best first, at most `limit` of them. Ties break by
// use count, recency, shorter name, then name, so ordering is deterministic.
std::vector<std::size_t> Rank(const std::vector<Entry>& entries, std::string_view query,
                              std::size_t limit);

// Collapses entries that point at the same path. The surviving entry prefers
// Application over Folder over File, keeps the newest modification time and
// the highest use count; first-seen order is preserved.
std::vector<Entry> Dedupe(std::vector<Entry> entries);

// Increments the use count of the entry at `path` (matched by PathKey).
// Returns false when no such entry exists.
bool RecordUse(std::vector<Entry>& entries, std::string_view path);

// Carries use counts from a previous index (usually the cache) onto a fresh
// scan, matched by PathKey. Returns how many entries inherited a count.
std::size_t CarryUseCounts(const std::vector<Entry>& previous, std::vector<Entry>& fresh);

// Cache codec. Line based and tolerant: unknown or malformed lines are
// skipped instead of failing the whole index.
std::string SerializeIndex(const std::vector<Entry>& entries, std::int64_t builtAt);
struct ParsedIndex {
    std::vector<Entry> entries;
    std::int64_t builtAt = 0;
};
ParsedIndex ParseIndex(std::string_view bytes);

// A cached index is stale when it was never built, is older than the TTL, or
// claims to be from the future (clock skew / corrupt cache).
bool IndexStale(std::int64_t builtAt, std::int64_t now, std::int64_t ttlSeconds);

// Canonical form of a hotkey string ("Alt+Space" -> "alt+space", modifier
// order and aliases folded) for equality checks; "" when unparsable/empty.
std::string CanonicalHotkey(std::string_view hotkey);
bool SameHotkey(std::string_view left, std::string_view right);

// Selection movement for the result list: wraps at both ends, and yields -1
// when there is nothing to select.
int MoveSelection(int current, int count, int delta);

}  // namespace lume::global_search
