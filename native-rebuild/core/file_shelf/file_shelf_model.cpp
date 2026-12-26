#include "core/file_shelf/file_shelf_model.h"
#include <algorithm>

namespace lume::file_shelf {
namespace {

constexpr std::string_view kHeader = "HaloDeskFileShelf/1";

bool IsBlank(char c) { return c == ' ' || c == '\t'; }

std::string_view Trimmed(std::string_view value) {
    while (!value.empty() && IsBlank(value.front())) value.remove_prefix(1);
    while (!value.empty() && IsBlank(value.back())) value.remove_suffix(1);
    return value;
}

bool AcceptablePath(std::string_view path) {
    return !Trimmed(path).empty() && path.size() <= kMaxPathBytes &&
           path.find('\0') == std::string_view::npos;
}

std::string Escape(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::optional<std::string> Unescape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\') {
            out += text[i];
            continue;
        }
        if (++i >= text.size()) return std::nullopt;
        switch (text[i]) {
            case '\\': out += '\\'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            default: return std::nullopt;
        }
    }
    return out;
}

}  // namespace

std::string NormalizeKey(std::string_view path) {
    const std::string_view trimmed = Trimmed(path);
    std::string out;
    out.reserve(trimmed.size());
    std::size_t i = 0;
    // Keep a leading UNC pair; every other run of separators collapses to one.
    if (trimmed.size() >= 2 && (trimmed[0] == '\\' || trimmed[0] == '/') &&
        (trimmed[1] == '\\' || trimmed[1] == '/')) {
        out = "\\\\";
        i = 2;
        while (i < trimmed.size() && (trimmed[i] == '\\' || trimmed[i] == '/')) ++i;
    }
    bool separator = false;
    for (; i < trimmed.size(); ++i) {
        char c = trimmed[i];
        if (c == '/' || c == '\\') {
            separator = true;
            continue;
        }
        if (separator && !out.empty()) out += '\\';
        separator = false;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        out += c;
    }
    // A trailing separator was already dropped above, except that a drive
    // root keeps its identity distinct from the drive-relative "C:".
    if (separator && out.size() == 2 && out[1] == ':') out += '\\';
    return out;
}

std::string DisplayName(std::string_view path) {
    const std::string_view trimmed = Trimmed(path);
    std::size_t end = trimmed.size();
    while (end > 0 && (trimmed[end - 1] == '\\' || trimmed[end - 1] == '/')) --end;
    if (end == 0) return std::string(trimmed);
    const std::size_t slash = trimmed.rfind('\\', end - 1);
    const std::size_t slashAlt = trimmed.rfind('/', end - 1);
    std::size_t cut = std::string_view::npos;
    if (slash != std::string_view::npos) cut = slash;
    if (slashAlt != std::string_view::npos && (cut == std::string_view::npos || slashAlt > cut)) cut = slashAlt;
    if (cut == std::string_view::npos || cut + 1 >= end) return std::string(trimmed.substr(0, end));
    return std::string(trimmed.substr(cut + 1, end - cut - 1));
}

Shelf::Shelf(State state) : state_(std::move(state)) {
    // A hand-built or deserialized state gets the same invariants as Add().
    State clean;
    clean.enabled = state_.enabled;
    Shelf scratch;
    for (const Item& item : state_.items) {
        if (scratch.Add({item.path}) && !item.exists)
            scratch.state_.items.back().exists = false;
    }
    clean.items = std::move(scratch.state_.items);
    state_ = std::move(clean);
}

bool Shelf::SetEnabled(bool enabled) {
    if (state_.enabled == enabled) return false;
    state_.enabled = enabled;
    return true;
}

bool Shelf::Contains(std::string_view path) const {
    const std::string key = NormalizeKey(path);
    return std::any_of(state_.items.begin(), state_.items.end(),
                       [&](const Item& item) { return NormalizeKey(item.path) == key; });
}

std::size_t Shelf::Add(const std::vector<std::string>& paths,
                       const std::function<bool(const std::string&)>& exists) {
    std::size_t added = 0;
    for (const std::string& path : paths) {
        if (state_.items.size() >= kMaxItems) break;
        if (!AcceptablePath(path) || Contains(path)) continue;
        Item item;
        item.path = std::string(Trimmed(path));
        item.exists = exists ? exists(item.path) : true;
        state_.items.push_back(std::move(item));
        ++added;
    }
    return added;
}

bool Shelf::RemoveAt(std::size_t index) {
    if (index >= state_.items.size()) return false;
    state_.items.erase(state_.items.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool Shelf::Remove(std::string_view path) {
    const std::string key = NormalizeKey(path);
    const auto found = std::find_if(state_.items.begin(), state_.items.end(),
                                    [&](const Item& item) { return NormalizeKey(item.path) == key; });
    if (found == state_.items.end()) return false;
    state_.items.erase(found);
    return true;
}

std::size_t Shelf::Clear() {
    const std::size_t removed = state_.items.size();
    state_.items.clear();
    return removed;
}

std::size_t Shelf::PruneMissing() {
    const std::size_t before = state_.items.size();
    state_.items.erase(std::remove_if(state_.items.begin(), state_.items.end(),
                                       [](const Item& item) { return !item.exists; }),
                       state_.items.end());
    return before - state_.items.size();
}

std::size_t Shelf::RefreshExists(const std::function<bool(const std::string&)>& exists) {
    if (!exists) return 0;
    std::size_t flipped = 0;
    for (Item& item : state_.items) {
        const bool now = exists(item.path);
        if (now != item.exists) {
            item.exists = now;
            ++flipped;
        }
    }
    return flipped;
}

std::vector<std::string> Shelf::DragPaths(const std::vector<std::size_t>& indices) const {
    std::vector<std::string> out;
    const auto take = [&](std::size_t index) {
        if (index >= state_.items.size()) return;
        const Item& item = state_.items[index];
        if (!item.exists) return;
        if (std::find(out.begin(), out.end(), item.path) == out.end()) out.push_back(item.path);
    };
    if (indices.empty()) {
        for (std::size_t i = 0; i < state_.items.size(); ++i) take(i);
    } else {
        // List order regardless of click order, so a multi-drag is stable.
        std::vector<std::size_t> sorted = indices;
        std::sort(sorted.begin(), sorted.end());
        for (const std::size_t index : sorted) take(index);
    }
    return out;
}

std::string Serialize(const State& state) {
    std::string out(kHeader);
    out += "\nenabled=";
    out += state.enabled ? '1' : '0';
    out += '\n';
    for (const Item& item : state.items) {
        out += "item=";
        out += Escape(item.path);
        out += '\n';
    }
    return out;
}

std::optional<State> Deserialize(std::string_view text) {
    // Tolerate a UTF-8 BOM from a hand edit.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    State state;
    bool headerSeen = false;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t newline = text.find('\n', at);
        std::string_view line =
            text.substr(at, newline == std::string_view::npos ? std::string_view::npos : newline - at);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!headerSeen) {
            if (Trimmed(line) != kHeader) return std::nullopt;
            headerSeen = true;
        } else if (line.rfind("enabled=", 0) == 0) {
            const std::string_view value = Trimmed(line.substr(8));
            if (value == "1" || value == "true") state.enabled = true;
            else if (value == "0" || value == "false") state.enabled = false;
        } else if (line.rfind("item=", 0) == 0) {
            if (const auto path = Unescape(line.substr(5)); path && AcceptablePath(*path))
                state.items.push_back(Item{*path, true});
        }
        if (newline == std::string_view::npos) break;
        at = newline + 1;
    }
    if (!headerSeen) return std::nullopt;
    // De-duplicate and cap through the same path as live adds. Existence is
    // not persisted: the caller re-stamps it against the real file system.
    return Shelf(std::move(state)).state();
}

}  // namespace lume::file_shelf
