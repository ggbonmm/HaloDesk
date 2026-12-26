#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace lume::screenshot {
// Pure decisions behind the Windows.Media.Ocr integration: which installed
// recognizer language to use, how big an image to hand the engine, and how
// recognized lines become clipboard text. The platform layer only executes
// these; keeping them here makes the no-Chinese-language-pack path testable
// without a Windows machine.

struct OcrLanguageChoice {
    // BCP-47 tag of the chosen recognizer, empty when none is installed.
    std::wstring tag;
    bool found = false;
    // True when any Chinese recognizer is installed, chosen or not. The UI
    // warns (and explains how to install the language pack) when this is
    // false instead of silently recognizing Chinese text with, say, English.
    bool chineseAvailable = false;
};

namespace ocr_detail {
inline wchar_t Lower(wchar_t value) {
    return value >= L'A' && value <= L'Z' ? static_cast<wchar_t>(value - L'A' + L'a') : value;
}
// True when `tag` is `prefix` or a subtag of it ("zh" matches "zh-Hans-CN"
// but not "zho"). Comparison is case-insensitive, as BCP-47 requires.
inline bool HasLanguagePrefix(const std::wstring& tag, const wchar_t* prefix) {
    std::size_t i = 0;
    for (; prefix[i] != L'\0'; ++i) {
        if (i >= tag.size() || Lower(tag[i]) != Lower(prefix[i])) return false;
    }
    return i == tag.size() || tag[i] == L'-';
}
}

// Preference order: Simplified Chinese, Traditional Chinese, any Chinese,
// English, then whatever is installed first. An empty list means the OCR
// feature has no recognizer at all on this machine.
inline OcrLanguageChoice ChooseOcrLanguage(const std::vector<std::wstring>& available) {
    OcrLanguageChoice choice;
    for (const auto& tag : available)
        if (ocr_detail::HasLanguagePrefix(tag, L"zh")) choice.chineseAvailable = true;
    constexpr const wchar_t* tiers[]{L"zh-hans", L"zh-hant", L"zh", L"en"};
    for (const wchar_t* tier : tiers) {
        for (const auto& tag : available) {
            if (!tag.empty() && ocr_detail::HasLanguagePrefix(tag, tier)) {
                choice.tag = tag;
                choice.found = true;
                return choice;
            }
        }
    }
    for (const auto& tag : available) {
        if (!tag.empty()) {
            choice.tag = tag;
            choice.found = true;
            return choice;
        }
    }
    return choice;
}

// Scale factor for the bitmap handed to the engine. The engine rejects
// images past its maximum dimension, and small captures recognize poorly, so
// tiny selections are upscaled (bounded, to limit memory) and oversized ones
// downscaled. Returns 0 for an image that cannot be recognized at all.
inline double OcrPrepareScale(int width, int height, int maxDimension) {
    if (width <= 0 || height <= 0 || maxDimension <= 0) return 0;
    const int longest = std::max(width, height);
    if (longest > maxDimension) return static_cast<double>(maxDimension) / longest;
    constexpr int PreferredLongest = 1024;
    constexpr double MaxUpscale = 3.0;
    if (longest < PreferredLongest) {
        const double upscale = std::min(MaxUpscale,
                                        static_cast<double>(PreferredLongest) / longest);
        // Never let upscaling push a side past the engine limit either.
        return std::min(upscale, static_cast<double>(maxDimension) / longest);
    }
    return 1.0;
}

struct OcrSize {
    int width = 0, height = 0;
    bool operator==(const OcrSize& other) const {
        return width == other.width && height == other.height;
    }
};

inline OcrSize OcrPreparedSize(int width, int height, int maxDimension) {
    const double scale = OcrPrepareScale(width, height, maxDimension);
    if (scale <= 0) return {};
    return {std::max(1, static_cast<int>(std::lround(width * scale))),
            std::max(1, static_cast<int>(std::lround(height * scale)))};
}

// Clipboard/viewer text from recognized lines: trim each line, drop blank
// ones, join with '\n' and no trailing newline. Word-level spacing inside a
// line is the engine's own and is preserved untouched.
inline std::wstring JoinOcrLines(const std::vector<std::wstring>& lines) {
    std::wstring result;
    for (const auto& line : lines) {
        std::size_t first = 0, last = line.size();
        while (first < last && (line[first] == L' ' || line[first] == L'\t' ||
                                line[first] == L'\r' || line[first] == L'\n'))
            ++first;
        while (last > first && (line[last - 1] == L' ' || line[last - 1] == L'\t' ||
                                line[last - 1] == L'\r' || line[last - 1] == L'\n'))
            --last;
        if (first == last) continue;
        if (!result.empty()) result.push_back(L'\n');
        result.append(line, first, last - first);
    }
    return result;
}
}
