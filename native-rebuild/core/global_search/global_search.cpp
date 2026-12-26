#include "core/global_search/global_search.h"
#include <algorithm>
#include <unordered_map>
#include <utility>

namespace lume::global_search {
namespace {

// Tolerant UTF-8 decode: an invalid byte becomes its own code point so
// matching never fails outright on a damaged name.
std::vector<std::uint32_t> Decode(std::string_view text) {
    std::vector<std::uint32_t> out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        std::uint32_t value = lead;
        if (lead >= 0xF0) { length = 4; value = lead & 0x07; }
        else if (lead >= 0xE0) { length = 3; value = lead & 0x0F; }
        else if (lead >= 0xC0) { length = 2; value = lead & 0x1F; }
        bool valid = length == 1 ? lead < 0x80 : i + length <= text.size();
        if (valid && length > 1) {
            for (std::size_t j = 1; j < length; ++j) {
                const auto next = static_cast<unsigned char>(text[i + j]);
                if ((next & 0xC0) != 0x80) { valid = false; break; }
                value = (value << 6) | (next & 0x3F);
            }
        }
        if (!valid) { out.push_back(lead); ++i; continue; }
        out.push_back(value);
        i += length;
    }
    return out;
}

void Encode(std::uint32_t value, std::string& out) {
    if (value < 0x80) {
        out.push_back(static_cast<char>(value));
    } else if (value < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (value >> 6)));
        out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
    } else if (value < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (value >> 12)));
        out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (value >> 18)));
        out.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
    }
}

bool IsSeparator(std::uint32_t c) {
    return c == ' ' || c == '\t' || c == '-' || c == '_' || c == '.' || c == '/' ||
           c == '\\' || c == 0x3000;
}

std::uint32_t Fold(std::uint32_t c) {
    if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;  // full-width ASCII
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return c;
}

std::vector<std::uint32_t> NormalizedPoints(std::string_view text) {
    std::vector<std::uint32_t> out;
    for (const auto raw : Decode(text)) {
        const auto c = Fold(raw);
        if (!IsSeparator(c)) out.push_back(c);
    }
    return out;
}

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return out;
}

bool StartsWith(const std::vector<std::uint32_t>& text, const std::vector<std::uint32_t>& prefix) {
    return text.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), text.begin());
}

// First index of `needle` in `text`, or -1.
int FindPoints(const std::vector<std::uint32_t>& text, const std::vector<std::uint32_t>& needle) {
    if (needle.empty() || needle.size() > text.size()) return -1;
    for (std::size_t i = 0; i + needle.size() <= text.size(); ++i)
        if (std::equal(needle.begin(), needle.end(), text.begin() + static_cast<std::ptrdiff_t>(i)))
            return static_cast<int>(i);
    return -1;
}

// Greedy subsequence match; -1 when `needle` is not a subsequence of `text`.
int SubsequenceScore(const std::vector<std::uint32_t>& text,
                     const std::vector<std::uint32_t>& needle) {
    std::size_t at = 0;
    int score = 0;
    int previous = -2;
    for (const auto wanted : needle) {
        bool found = false;
        while (at < text.size()) {
            const int index = static_cast<int>(at++);
            if (text[static_cast<std::size_t>(index)] != wanted) continue;
            score += index == previous + 1 ? 60 : 10;         // consecutive run
            if (index == 0) score += 40;                      // anchored at start
            if (previous >= 0) score -= std::min(120, (index - previous - 1) * 12);
            previous = index;
            found = true;
            break;
        }
        if (!found) return -1;
    }
    return score;
}

// Word starts of the display name (separators and camelCase humps), each
// normalized, for "vs" matching "Visual Studio" style queries.
std::vector<std::vector<std::uint32_t>> Words(std::string_view name) {
    std::vector<std::vector<std::uint32_t>> words;
    std::vector<std::uint32_t> current;
    std::uint32_t previous = 0;
    for (const auto raw : Decode(name)) {
        const bool hump = previous >= 'a' && previous <= 'z' && raw >= 'A' && raw <= 'Z';
        if (IsSeparator(Fold(raw)) || hump) {
            if (!current.empty()) { words.push_back(std::move(current)); current.clear(); }
            if (IsSeparator(Fold(raw))) { previous = raw; continue; }
        }
        current.push_back(Fold(raw));
        previous = raw;
    }
    if (!current.empty()) words.push_back(std::move(current));
    return words;
}

int KindBonus(Kind kind) {
    switch (kind) {
        case Kind::Application: return 240;
        case Kind::Folder: return 120;
        case Kind::File: return 0;
    }
    return 0;
}

// Roughly one point per month since 2020, capped, so recency nudges ordering
// without ever crossing a match tier.
int RecencyBonus(std::int64_t modified, int cap) {
    constexpr std::int64_t kEpoch2020 = 1577836800;
    constexpr std::int64_t kMonth = 30LL * 24 * 3600;
    if (modified <= kEpoch2020) return 0;
    return static_cast<int>(std::min<std::int64_t>(cap, (modified - kEpoch2020) / kMonth));
}

std::string EscapeField(std::string_view field) {
    std::string out;
    out.reserve(field.size());
    for (const char c : field) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

bool UnescapeField(std::string_view field, std::string& out) {
    out.clear();
    for (std::size_t i = 0; i < field.size(); ++i) {
        if (field[i] != '\\') { out.push_back(field[i]); continue; }
        if (++i >= field.size()) return false;
        switch (field[i]) {
            case '\\': out.push_back('\\'); break;
            case 't': out.push_back('\t'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            default: return false;
        }
    }
    return true;
}

bool ParseInt64(std::string_view text, std::int64_t& out) {
    if (text.empty() || text.size() > 19) return false;
    std::size_t i = text.front() == '-' ? 1 : 0;
    if (i == text.size()) return false;
    std::int64_t value = 0;
    for (; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        value = value * 10 + (text[i] - '0');
    }
    out = text.front() == '-' ? -value : value;
    return true;
}

}  // namespace

std::string NormalizeKey(std::string_view text) {
    std::string out;
    for (const auto point : NormalizedPoints(text)) Encode(point, out);
    return out;
}

std::string PathKey(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    bool slash = false;
    for (const char raw : path) {
        char c = raw == '\\' ? '/' : raw;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c == '/') {
            if (slash) continue;
            slash = true;
        } else {
            slash = false;
        }
        out.push_back(c);
    }
    while (out.size() > 1 && out.back() == '/' &&
           !(out.size() == 3 && out[1] == ':'))  // keep a drive root "c:/"
        out.pop_back();
    return out;
}

std::string ExtensionOf(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    const auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size()) return {};
    return LowerAscii(name.substr(dot + 1));
}

std::string DisplayNameFromPath(std::string_view path, Kind kind) {
    std::string_view trimmed = path;
    while (trimmed.size() > 1 && (trimmed.back() == '/' || trimmed.back() == '\\'))
        trimmed.remove_suffix(1);
    const auto slash = trimmed.find_last_of("/\\");
    std::string name(slash == std::string_view::npos ? trimmed : trimmed.substr(slash + 1));
    if (kind == Kind::Application) {
        const auto extension = ExtensionOf(name);
        if (extension == "lnk" || extension == "url" || extension == "exe") {
            const auto dot = name.find_last_of('.');
            if (dot != std::string::npos && dot > 0) name.resize(dot);
        }
    }
    return name;
}

bool IsIndexNoiseName(std::string_view fileName) {
    const auto name = LowerAscii(fileName);
    if (name.empty() || name.front() == '.') return true;
    if (name.rfind("~$", 0) == 0) return true;  // Office lock file
    static constexpr const char* kNoise[] = {
        "desktop.ini", "thumbs.db", "ehthumbs.db", "ntuser.dat", "ntuser.ini",
        "iconcache.db", "iconcache.db-wal",
    };
    for (const char* noise : kNoise)
        if (name == noise) return true;
    const auto extension = ExtensionOf(name);
    return extension == "tmp" || extension == "temp" || extension == "crdownload" ||
           extension == "part" || extension == "partial" || extension == "download";
}

std::optional<int> Score(std::string_view query, const Entry& entry) {
    const auto needle = NormalizedPoints(query);
    const int shared = KindBonus(entry.kind) + std::min(entry.useCount, 40) * 6;
    if (needle.empty())
        return 1000 + shared + RecencyBonus(entry.modified, 200);
    const auto name = NormalizedPoints(entry.name);
    if (name.empty()) return std::nullopt;
    const int lengthPenalty =
        std::min(500, static_cast<int>(name.size() > needle.size() ? name.size() - needle.size() : 0) * 4);
    int base = -1;
    if (name == needle) {
        base = 10000;
    } else if (StartsWith(name, needle)) {
        base = 8000 - lengthPenalty;
    } else {
        for (const auto& word : Words(entry.name)) {
            if (StartsWith(word, needle)) { base = 7000 - lengthPenalty; break; }
        }
        if (base < 0) {
            const int at = FindPoints(name, needle);
            if (at >= 0) base = 6000 - at * 8 - lengthPenalty;
        }
        if (base < 0) {
            const int fuzzy = SubsequenceScore(name, needle);
            if (fuzzy >= 0) base = 4000 + fuzzy - lengthPenalty;
        }
        if (base < 0 && FindPoints(NormalizedPoints(entry.path), needle) >= 0)
            base = 2000 - lengthPenalty;
    }
    if (base < 0) return std::nullopt;
    return base + shared + RecencyBonus(entry.modified, 60);
}

std::vector<std::size_t> Rank(const std::vector<Entry>& entries, std::string_view query,
                              std::size_t limit) {
    struct Scored { std::size_t index; int score; };
    std::vector<Scored> scored;
    scored.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (const auto score = Score(query, entries[i])) scored.push_back({i, *score});
    std::sort(scored.begin(), scored.end(), [&](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        const auto& left = entries[a.index];
        const auto& right = entries[b.index];
        if (left.useCount != right.useCount) return left.useCount > right.useCount;
        if (left.modified != right.modified) return left.modified > right.modified;
        if (left.name.size() != right.name.size()) return left.name.size() < right.name.size();
        if (left.name != right.name) return left.name < right.name;
        return left.path < right.path;
    });
    if (scored.size() > limit) scored.resize(limit);
    std::vector<std::size_t> out;
    out.reserve(scored.size());
    for (const auto& item : scored) out.push_back(item.index);
    return out;
}

std::vector<Entry> Dedupe(std::vector<Entry> entries) {
    std::vector<Entry> out;
    out.reserve(entries.size());
    std::unordered_map<std::string, std::size_t> seen;
    const auto rank = [](Kind kind) {
        return kind == Kind::Application ? 2 : kind == Kind::Folder ? 1 : 0;
    };
    for (auto& entry : entries) {
        if (entry.name.empty() || entry.path.empty()) continue;
        const auto key = PathKey(entry.path);
        const auto found = seen.find(key);
        if (found == seen.end()) {
            seen.emplace(key, out.size());
            out.push_back(std::move(entry));
            continue;
        }
        auto& kept = out[found->second];
        kept.modified = std::max(kept.modified, entry.modified);
        kept.useCount = std::max(kept.useCount, entry.useCount);
        if (rank(entry.kind) > rank(kept.kind)) {
            kept.kind = entry.kind;
            kept.name = std::move(entry.name);
        }
    }
    return out;
}

bool RecordUse(std::vector<Entry>& entries, std::string_view path) {
    const auto key = PathKey(path);
    for (auto& entry : entries) {
        if (PathKey(entry.path) != key) continue;
        if (entry.useCount < 100000) ++entry.useCount;
        return true;
    }
    return false;
}

std::size_t CarryUseCounts(const std::vector<Entry>& previous, std::vector<Entry>& fresh) {
    std::unordered_map<std::string, int> counts;
    for (const auto& entry : previous)
        if (entry.useCount > 0) counts[PathKey(entry.path)] = entry.useCount;
    std::size_t carried = 0;
    for (auto& entry : fresh) {
        const auto found = counts.find(PathKey(entry.path));
        if (found == counts.end()) continue;
        entry.useCount = std::max(entry.useCount, found->second);
        ++carried;
    }
    return carried;
}

std::string SerializeIndex(const std::vector<Entry>& entries, std::int64_t builtAt) {
    std::string out = "lume-global-search-index\t1\t" + std::to_string(builtAt) + "\n";
    for (const auto& entry : entries) {
        if (entry.name.empty() || entry.path.empty()) continue;
        out.push_back(entry.kind == Kind::Application ? 'A' : entry.kind == Kind::Folder ? 'D' : 'F');
        out.push_back('\t');
        out += std::to_string(entry.modified);
        out.push_back('\t');
        out += std::to_string(entry.useCount);
        out.push_back('\t');
        out += EscapeField(entry.name);
        out.push_back('\t');
        out += EscapeField(entry.path);
        out.push_back('\n');
    }
    return out;
}

ParsedIndex ParseIndex(std::string_view bytes) {
    ParsedIndex parsed;
    bool header = true;
    while (!bytes.empty()) {
        const auto newline = bytes.find('\n');
        auto line = bytes.substr(0, newline == std::string_view::npos ? bytes.size() : newline);
        bytes = newline == std::string_view::npos ? std::string_view{} : bytes.substr(newline + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (header) {
            header = false;
            constexpr std::string_view kMagic = "lume-global-search-index\t1\t";
            if (line.substr(0, kMagic.size()) != kMagic) return {};
            std::int64_t builtAt = 0;
            if (!ParseInt64(line.substr(kMagic.size()), builtAt)) return {};
            parsed.builtAt = builtAt;
            continue;
        }
        std::string_view fields[5];
        std::size_t count = 0;
        std::string_view rest = line;
        while (count < 5) {
            const auto tab = rest.find('\t');
            fields[count++] = rest.substr(0, tab == std::string_view::npos ? rest.size() : tab);
            if (tab == std::string_view::npos) break;
            rest = rest.substr(tab + 1);
        }
        if (count != 5 || fields[0].size() != 1) continue;
        Entry entry;
        if (fields[0] == "A") entry.kind = Kind::Application;
        else if (fields[0] == "D") entry.kind = Kind::Folder;
        else if (fields[0] == "F") entry.kind = Kind::File;
        else continue;
        std::int64_t useCount = 0;
        if (!ParseInt64(fields[1], entry.modified) || !ParseInt64(fields[2], useCount) ||
            useCount < 0 || useCount > 100000)
            continue;
        entry.useCount = static_cast<int>(useCount);
        if (!UnescapeField(fields[3], entry.name) || !UnescapeField(fields[4], entry.path) ||
            entry.name.empty() || entry.path.empty())
            continue;
        parsed.entries.push_back(std::move(entry));
    }
    return parsed;
}

bool IndexStale(std::int64_t builtAt, std::int64_t now, std::int64_t ttlSeconds) {
    return builtAt <= 0 || builtAt > now || now - builtAt > ttlSeconds;
}

std::string CanonicalHotkey(std::string_view hotkey) {
    bool ctrl = false, alt = false, shift = false, win = false;
    std::string key;
    std::size_t start = 0;
    while (start <= hotkey.size()) {
        const auto plus = hotkey.find('+', start);
        auto token = hotkey.substr(start, plus == std::string_view::npos ? hotkey.size() - start
                                                                         : plus - start);
        start = plus == std::string_view::npos ? hotkey.size() + 1 : plus + 1;
        while (!token.empty() && (token.front() == ' ' || token.front() == '\t')) token.remove_prefix(1);
        while (!token.empty() && (token.back() == ' ' || token.back() == '\t')) token.remove_suffix(1);
        if (token.empty()) return {};
        const auto lowered = LowerAscii(token);
        if (lowered == "ctrl" || lowered == "control") ctrl = true;
        else if (lowered == "alt" || lowered == "option") alt = true;
        else if (lowered == "shift") shift = true;
        else if (lowered == "win" || lowered == "super" || lowered == "meta" || lowered == "cmd") win = true;
        else {
            if (!key.empty()) return {};
            if (lowered == "return") key = "enter";
            else if (lowered == "esc") key = "escape";
            else key = lowered;
        }
    }
    if (key.empty() || !(ctrl || alt || shift || win)) return {};
    std::string out;
    const auto add = [&](bool present, const char* name) {
        if (!present) return;
        if (!out.empty()) out.push_back('+');
        out += name;
    };
    add(ctrl, "ctrl");
    add(alt, "alt");
    add(shift, "shift");
    add(win, "win");
    out.push_back('+');
    out += key;
    return out;
}

bool SameHotkey(std::string_view left, std::string_view right) {
    const auto a = CanonicalHotkey(left);
    return !a.empty() && a == CanonicalHotkey(right);
}

int MoveSelection(int current, int count, int delta) {
    if (count <= 0) return -1;
    if (current < 0 || current >= count) return delta >= 0 ? 0 : count - 1;
    const int moved = (current + delta) % count;
    return moved < 0 ? moved + count : moved;
}

}  // namespace lume::global_search
