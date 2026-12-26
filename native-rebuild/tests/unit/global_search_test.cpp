#include "core/global_search/global_search.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace lume::global_search;

int main() {
    unsigned count = 0;
    const auto check = [&](bool ok, const char* text) {
        ++count;
        if (!ok) { std::cerr << "failed: " << text << '\n'; std::exit(1); }
    };
    const auto entry = [](std::string name, std::string path, Kind kind = Kind::File,
                          std::int64_t modified = 0, int use = 0) {
        return Entry{std::move(name), std::move(path), kind, modified, use};
    };

    // Normalization folds case, width and separators.
    check(NormalizeKey("Visual Studio Code") == "visualstudiocode", "normalize spaces/case");
    check(NormalizeKey("ＶＳ－Code_1.2") == "vscode12", "normalize full-width/separators");
    check(NormalizeKey("微信") == "微信", "normalize keeps CJK");
    check(PathKey("C:\\Users\\George\\Desktop\\") == "c:/users/george/desktop", "path key");
    check(PathKey("C:\\") == "c:/", "path key keeps drive root");
    check(PathKey("\\\\Server\\Share\\a//b") == "/server/share/a/b", "path key collapses slashes");

    // Display names and noise filtering.
    check(DisplayNameFromPath("C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\微信.lnk",
                             Kind::Application) == "微信", "shortcut display name");
    check(DisplayNameFromPath("C:\\Tools\\Code.exe", Kind::Application) == "Code", "exe display name");
    check(DisplayNameFromPath("C:\\Docs\\方案 v2.docx", Kind::File) == "方案 v2.docx", "file keeps extension");
    check(DisplayNameFromPath("C:\\Docs\\毕设\\", Kind::Folder) == "毕设", "folder display name");
    check(ExtensionOf("a/b/Photo.JPG") == "jpg" && ExtensionOf("a/b/.gitignore").empty() &&
          ExtensionOf("a/b/README").empty(), "extensions");
    check(IsIndexNoiseName("desktop.ini") && IsIndexNoiseName("~$方案.docx") &&
          IsIndexNoiseName("movie.crdownload") && IsIndexNoiseName(".hidden") &&
          !IsIndexNoiseName("方案.docx") && !IsIndexNoiseName("微信.lnk"), "noise names");

    // Matching tiers: exact > prefix > word prefix > substring > fuzzy > path.
    const std::vector<Entry> apps = {
        entry("Code", "C:\\Apps\\Code.lnk", Kind::Application),
        entry("Visual Studio Code", "C:\\Apps\\VS Code.lnk", Kind::Application),
        entry("Codec Pack", "C:\\Apps\\Codec.lnk", Kind::Application),
        entry("MyCodeNotes", "C:\\Docs\\MyCodeNotes.txt"),
        entry("微信", "C:\\Apps\\微信.lnk", Kind::Application),
        entry("毕业设计", "C:\\Docs\\毕业设计.docx"),
        entry("readme", "C:\\code\\readme.txt"),
    };
    check(Score("code", apps[0]) > Score("code", apps[2]), "exact beats prefix");
    check(Score("code", apps[2]) > Score("code", apps[1]), "prefix beats word prefix");
    check(Score("code", apps[1]) > Score("code", apps[3]), "word prefix beats substring");
    check(Score("vsc", apps[1]).has_value(), "fuzzy subsequence matches");
    check(Score("code", apps[6]).has_value() &&
          Score("code", apps[3]) > Score("code", apps[6]), "path match ranks last");
    check(!Score("zzzz", apps[0]).has_value(), "non-match has no score");
    check(Score("微信", apps[4]) > Score("微", apps[4]), "CJK exact beats prefix");
    check(Score("毕设", apps[5]).has_value(), "CJK fuzzy subsequence matches");
    check(Score("VISUAL studio", apps[1]).has_value(), "query case/separators fold");

    const auto ranked = Rank(apps, "code", 3);
    check(ranked.size() == 3 && ranked[0] == 0 && ranked[1] == 2 && ranked[2] == 1,
          "rank order and limit");
    check(Rank(apps, "no-such-thing", 8).empty(), "rank of no match is empty");

    // Empty query: frequent applications first, then recent files.
    const std::vector<Entry> mixed = {
        entry("old.txt", "C:\\Docs\\old.txt", Kind::File, 1600000000, 0),
        entry("微信", "C:\\Apps\\微信.lnk", Kind::Application, 1600000000, 9),
        entry("new.docx", "C:\\Docs\\new.docx", Kind::File, 1760000000, 0),
        entry("资料", "C:\\Docs\\资料", Kind::Folder, 1760000000, 0),
    };
    const auto opening = Rank(mixed, "", 8);
    check(opening.size() == 4 && opening[0] == 1, "empty query puts frequent app first");
    check(Score("", mixed[1]) > Score("", mixed[3]) &&
          Score("", mixed[3]) > Score("", mixed[2]) &&
          Score("", mixed[2]) > Score("", mixed[0]), "empty query kind/recency order");

    // Dedupe prefers the application view of a path and merges counters.
    auto deduped = Dedupe({
        entry("微信.lnk", "C:\\Desktop\\微信.lnk", Kind::File, 100, 3),
        entry("微信", "c:/desktop/微信.lnk", Kind::Application, 200, 1),
        entry("微信", "C:\\Apps\\微信.lnk", Kind::Application, 150, 0),
        entry("", "C:\\Docs\\x.txt"),
    });
    check(deduped.size() == 2 && deduped[0].kind == Kind::Application &&
          deduped[0].name == "微信" && deduped[0].modified == 200 && deduped[0].useCount == 3,
          "dedupe merges by path");
    check(RecordUse(deduped, "C:\\DESKTOP\\微信.lnk") && deduped[0].useCount == 4,
          "record use by path key");
    check(!RecordUse(deduped, "C:\\Docs\\missing.txt"), "record use misses cleanly");

    std::vector<Entry> fresh = {entry("微信", "c:/desktop/微信.lnk", Kind::Application)};
    check(CarryUseCounts(deduped, fresh) == 1 && fresh[0].useCount == 4, "carry use counts");

    // Cache codec round-trips, escapes separators and tolerates damage.
    const std::vector<Entry> cached = {
        entry("微信", "C:\\Apps\\微信.lnk", Kind::Application, 1760000000, 7),
        entry("a\tb\\c", "C:\\Docs\\a\tb.txt", Kind::File, 0, 0),
        entry("毕设", "C:\\Docs\\毕设", Kind::Folder, 1750000000, 2),
    };
    const auto parsed = ParseIndex(SerializeIndex(cached, 1760000100));
    check(parsed.builtAt == 1760000100 && parsed.entries == cached, "cache round trip");
    const auto damaged = ParseIndex(
        "lume-global-search-index\t1\t42\n"
        "X\t1\t1\tbad\tC:\\\\bad\n"
        "F\tnotanumber\t1\tbad\tC:\\\\bad\n"
        "F\t10\t1\tok\tC:\\\\Docs\\\\ok.txt\n"
        "garbage line\n");
    check(damaged.builtAt == 42 && damaged.entries.size() == 1 &&
          damaged.entries[0].name == "ok", "cache skips malformed lines");
    check(ParseIndex("not an index\n").entries.empty(), "cache rejects foreign bytes");
    check(ParseIndex("").builtAt == 0, "empty cache has no build time");
    check(IndexStale(0, 1000, 60) && IndexStale(100, 1000, 60) &&
          IndexStale(2000, 1000, 60) && !IndexStale(970, 1000, 60), "index staleness");

    // Hotkey canonicalization drives the launchpad/search arbitration.
    check(CanonicalHotkey("Alt+Space") == "alt+space", "canonical hotkey");
    check(SameHotkey("Space+Alt", "alt+space") && SameHotkey("Control+Shift+V", "shift+ctrl+v") &&
          SameHotkey("Option+Return", "alt+enter"), "hotkey aliases and order");
    check(!SameHotkey("Alt+Space", "Ctrl+Space") && !SameHotkey("", "") &&
          CanonicalHotkey("Space").empty() && CanonicalHotkey("Alt+").empty() &&
          CanonicalHotkey("Alt+A+B").empty(), "hotkey rejects invalid forms");

    // Selection wraps and handles the empty list.
    check(MoveSelection(0, 3, 1) == 1 && MoveSelection(2, 3, 1) == 0 &&
          MoveSelection(0, 3, -1) == 2 && MoveSelection(-1, 3, 1) == 0 &&
          MoveSelection(-1, 3, -1) == 2 && MoveSelection(0, 0, 1) == -1,
          "selection movement");

    std::cout << "passed " << count << " global search checks\n";
    return 0;
}
