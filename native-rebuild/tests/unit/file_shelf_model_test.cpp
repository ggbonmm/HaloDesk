#include "core/file_shelf/file_shelf_model.h"
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace {
int failures = 0;
void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}
using namespace lume::file_shelf;
}  // namespace

int main() {
    // NormalizeKey / DisplayName
    Check("key folds case and separators",
          NormalizeKey("C:/Users/George/Report.PDF") == NormalizeKey("c:\\users\\george\\report.pdf"));
    Check("key collapses repeats and trailing slash",
          NormalizeKey("D:\\\\a\\\\b\\") == "d:\\a\\b");
    Check("key keeps UNC prefix", NormalizeKey("//server/share/f.txt") == "\\\\server\\share\\f.txt");
    Check("key keeps drive root distinct", NormalizeKey("C:\\") == "c:\\" && NormalizeKey("C:") == "c:");
    Check("key trims blanks", NormalizeKey("  D:\\a.txt  ") == "d:\\a.txt");
    Check("display name is basename", DisplayName("C:\\a\\b\\报告.docx") == "报告.docx");
    Check("display name of folder with trailing slash", DisplayName("C:\\a\\文件夹\\") == "文件夹");
    Check("display name of UNC share", DisplayName("\\\\server\\share") == "share");

    // Add / de-duplicate / cap
    Shelf shelf;
    Check("enabled by default", shelf.enabled() && shelf.empty());
    Check("add stages in order",
          shelf.Add({"C:\\a.txt", "D:\\b\\c.png"}) == 2 && shelf.size() == 2 &&
              shelf.state().items[0].path == "C:\\a.txt");
    Check("add de-duplicates case/separator variants",
          shelf.Add({"c:/A.TXT", "D:\\b\\c.png\\", "E:\\new.txt"}) == 1 && shelf.size() == 3);
    Check("add skips empty and blank paths", shelf.Add({"", "   "}) == 0 && shelf.size() == 3);
    Check("contains uses normalized key", shelf.Contains("e:/NEW.txt") && !shelf.Contains("E:\\other.txt"));
    Shelf capped;
    std::vector<std::string> many;
    for (std::size_t i = 0; i < kMaxItems + 5; ++i) many.push_back("C:\\f" + std::to_string(i) + ".txt");
    Check("add caps at kMaxItems", capped.Add(many) == kMaxItems && capped.size() == kMaxItems);

    // Existence stamping, refresh, prune
    const std::set<std::string> present{"C:\\a.txt", "E:\\new.txt"};
    const auto exists = [&](const std::string& path) { return present.count(path) != 0; };
    Check("refresh flips missing flags", shelf.RefreshExists(exists) == 1 &&
                                             !shelf.state().items[1].exists &&
                                             shelf.state().items[0].exists);
    Check("refresh again is stable", shelf.RefreshExists(exists) == 0);
    Check("drag paths skip missing", shelf.DragPaths() ==
                                         std::vector<std::string>{"C:\\a.txt", "E:\\new.txt"});
    Check("drag paths honour selection in list order",
          shelf.DragPaths({2, 0, 2, 99}) == std::vector<std::string>{"C:\\a.txt", "E:\\new.txt"});
    Check("drag paths of only-missing selection is empty", shelf.DragPaths({1}).empty());
    Check("prune removes missing only", shelf.PruneMissing() == 1 && shelf.size() == 2);
    Shelf stamped;
    Check("add stamps existence from predicate",
          stamped.Add({"C:\\a.txt", "C:\\gone.txt"}, exists) == 2 &&
              stamped.state().items[0].exists && !stamped.state().items[1].exists);

    // Remove / clear / switch
    Check("remove by variant path", shelf.Remove("c:/a.txt") && shelf.size() == 1);
    Check("remove missing path fails", !shelf.Remove("C:\\a.txt"));
    Check("remove at index", shelf.RemoveAt(0) && shelf.empty() && !shelf.RemoveAt(0));
    shelf.Add({"C:\\x.txt", "C:\\y.txt"});
    Check("clear reports count", shelf.Clear() == 2 && shelf.empty() && shelf.Clear() == 0);
    Check("switch toggles once", shelf.SetEnabled(false) && !shelf.enabled() &&
                                     !shelf.SetEnabled(false) && shelf.SetEnabled(true));

    // Persistence round-trip, including awkward paths
    State state;
    state.enabled = false;
    state.items = {{"C:\\Users\\George\\报告 终稿.docx", true},
                   {"D:\\tab\tand\\back\\slash.txt", false},
                   {"\\\\server\\share\\f.txt", true}};
    const std::string text = Serialize(state);
    const auto loaded = Deserialize(text);
    Check("round-trip keeps switch and paths",
          loaded && !loaded->enabled && loaded->items.size() == 3 &&
              loaded->items[0].path == state.items[0].path &&
              loaded->items[1].path == state.items[1].path &&
              loaded->items[2].path == state.items[2].path);
    Check("existence is not persisted (re-stamped by caller)",
          loaded && loaded->items[1].exists);
    Check("serialize is stable", loaded && Serialize(*loaded) == text);

    // Tolerant / rejecting loads
    Check("foreign file rejected", !Deserialize("{\"enabled\":true}").has_value());
    Check("empty file rejected", !Deserialize("").has_value());
    const auto messy = Deserialize(
        "HaloDeskFileShelf/1\r\nenabled=0\r\nbogus line\r\nitem=C:\\\\a.txt\r\n"
        "item=c:\\\\A.TXT\r\nitem=bad\\qescape\r\nitem=\r\nfuture=1\r\n");
    Check("messy file loads, de-duplicates, skips bad lines",
          messy && !messy->enabled && messy->items.size() == 1 &&
              messy->items[0].path == "C:\\a.txt");
    const auto defaults = Deserialize("HaloDeskFileShelf/1\n");
    Check("header-only file defaults enabled and empty",
          defaults && defaults->enabled && defaults->items.empty());
    const auto bom = Deserialize("\xEF\xBB\xBFHaloDeskFileShelf/1\nenabled=true\nitem=D:\\\\x.txt\n");
    Check("BOM and true/false spellings load",
          bom && bom->enabled && bom->items.size() == 1 && bom->items[0].path == "D:\\x.txt");

    // Hand-built state gets invariants applied
    Shelf hand(State{true, {{"C:\\a.txt", true}, {"c:/A.txt", false}, {"", true}}});
    Check("constructor de-duplicates and drops blanks", hand.size() == 1);

    std::printf(failures ? "%d failures\n" : "all file shelf model checks passed\n", failures);
    return failures ? 1 : 0;
}
