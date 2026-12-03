// Config round-trips through a temporary INI file.
#include "config.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <fstream>

using namespace st;
using Catch::Approx;

namespace {

// A scratch file that is deleted when the test ends.
struct TempIni {
    std::wstring path;
    TempIni() {
        std::array<wchar_t, MAX_PATH> dir{};
        GetTempPathW(static_cast<DWORD>(dir.size()), dir.data());
        std::array<wchar_t, MAX_PATH> file{};
        GetTempFileNameW(dir.data(), L"stt", 0, file.data());
        path = file.data();
    }
    ~TempIni() { DeleteFileW(path.c_str()); }
    void Write(const char* text) const {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << text;
    }
};

constexpr char kIni[] =
    "[settings]\r\n"
    "refresh_seconds=5\r\n"          // below the floor: clamped to 10
    "default_range=5y\r\n"           // case-insensitive
    "inset_range=1D\r\n"             // not allowed: falls back to 5Y
    "theme=Dark\r\n"
    "start_minimized=1\r\n"
    "url_template=https://example.test/{symbol}?r={range}&i={interval}\r\n"
    "quote_url_template=\r\n"
    "\r\n"
    "[stocks]\r\n"
    "; a comment line\r\n"
    "RY.TO=Royal Bank of Canada\r\n"
    "DOL.TO=\r\n"
    "\r\n"
    "[holdings]\r\n"
    "RY.TO=100,250.5\r\n"
    "\r\n"
    "[alerts]\r\n"
    "DOL.TO=0,150\r\n";

} // namespace

namespace {

Config FourTickers(bool a, bool b, bool c, bool d) {
    Config cfg;
    const std::array<const wchar_t*, 4> symbols{ L"A", L"B", L"C", L"D" };
    const std::array<bool, 4> monitored{ a, b, c, d };
    for (size_t i = 0; i < symbols.size(); ++i) {
        cfg.stocks[i].symbol = symbols[i];
        cfg.stocks[i].monitored = monitored[i];
    }
    cfg.stockCount = symbols.size();
    return cfg;
}

} // namespace

TEST_CASE("BuildListRows puts Monitor first and keeps file order inside each group") {
    const ListRows rows = BuildListRows(FourTickers(false, true, false, true));
    REQUIRE(rows.count == 4);
    CHECK(rows.monitorCount == 2);
    CHECK(rows.stockAt == std::array<size_t, kMaxStocks>{ 1, 3, 0, 2 });
    for (size_t row = 0; row < rows.count; ++row) { CHECK(rows.rowOf[rows.stockAt[row]] == row); }
    CHECK(rows.HeaderAbove(0));
    CHECK_FALSE(rows.HeaderAbove(1));
    CHECK(rows.HeaderAbove(2));
    CHECK_FALSE(rows.HeaderAbove(3));
    CHECK(rows.IsMonitorRow(1));
    CHECK_FALSE(rows.IsMonitorRow(2));
}

TEST_CASE("BuildListRows shows no headings until something is monitored") {
    const ListRows none = BuildListRows(FourTickers(false, false, false, false));
    CHECK(none.monitorCount == 0);
    CHECK(none.stockAt == std::array<size_t, kMaxStocks>{ 0, 1, 2, 3 });
    for (size_t row = 0; row < none.count; ++row) { CHECK_FALSE(none.HeaderAbove(row)); }

    const ListRows all = BuildListRows(FourTickers(true, true, true, true));
    CHECK(all.monitorCount == 4);
    CHECK(all.HeaderAbove(0));
    for (size_t row = 1; row < all.count; ++row) { CHECK_FALSE(all.HeaderAbove(row)); }

    const ListRows empty = BuildListRows(Config{});
    CHECK(empty.count == 0);
}

TEST_CASE("NeighbourInGroup steps over the other group and stops at the group's ends") {
    const Config cfg = FourTickers(true, false, true, false);
    CHECK(NeighbourInGroup(cfg, 0, +1) == 2);   // over B
    CHECK(NeighbourInGroup(cfg, 2, -1) == 0);
    CHECK(NeighbourInGroup(cfg, 1, +1) == 3);   // over C
    // Each is at an end of its group, although the array goes on in that direction.
    CHECK(NeighbourInGroup(cfg, 2, +1) == cfg.stockCount);
    CHECK(NeighbourInGroup(cfg, 1, -1) == cfg.stockCount);
    CHECK(NeighbourInGroup(cfg, 0, -1) == cfg.stockCount);
    CHECK(NeighbourInGroup(cfg, 3, +1) == cfg.stockCount);
}

TEST_CASE("[monitor] loads, writes and is shared across lists") {
    TempIni ini;
    ini.Write("[stocks]\r\nRY.TO=Royal\r\nDOL.TO=Dollarama\r\n"
              "[stocks.Banks]\r\nRY.TO=Royal\r\n"
              "[monitor]\r\nry.to=1\r\n");   // keys are case-insensitive, as everywhere in the INI
    Config cfg;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(cfg.stockCount == 2);
    CHECK(cfg.stocks[0].monitored);
    CHECK_FALSE(cfg.stocks[1].monitored);

    Config banks;
    REQUIRE(LoadConfig(ini.path, L"Banks", banks, err));
    CHECK(banks.stocks[0].monitored);

    REQUIRE(WriteMonitored(ini.path, L"DOL.TO", true, err));
    CHECK(ReadMonitored(ini.path, L"DOL.TO"));
    REQUIRE(WriteMonitored(ini.path, L"DOL.TO", false, err));
    CHECK_FALSE(ReadMonitored(ini.path, L"DOL.TO"));
}

TEST_CASE("Removing a ticker clears [monitor] only when no other list has it") {
    TempIni ini;
    ini.Write("[stocks]\r\nRY.TO=Royal\r\nDOL.TO=Dollarama\r\n"
              "[stocks.Banks]\r\nRY.TO=Royal\r\n"
              "[monitor]\r\nRY.TO=1\r\nDOL.TO=1\r\n");
    Config cfg;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(DeleteStockEntry(cfg, L"RY.TO", err));
    CHECK(ReadMonitored(ini.path, L"RY.TO"));       // still in Banks
    REQUIRE(DeleteStockEntry(cfg, L"DOL.TO", err));
    CHECK_FALSE(ReadMonitored(ini.path, L"DOL.TO"));
}

TEST_CASE("A new ticker with monitored unset does not clear another list's flag") {
    TempIni ini;
    ini.Write("[stocks]\r\nDOL.TO=Dollarama\r\n[stocks.Banks]\r\n; x\r\n[monitor]\r\nRY.TO=1\r\n");
    Config banks;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"Banks", banks, err));
    StockEntry e;
    e.symbol = L"RY.TO";
    e.name = L"Royal";
    REQUIRE(WriteStockEntry(banks, e, err));
    CHECK(ReadMonitored(ini.path, L"RY.TO"));
}

TEST_CASE("LoadConfig reads settings, stocks, holdings and alerts") {
    TempIni ini;
    ini.Write(kIni);
    Config cfg;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.refreshSeconds == 10u);
    CHECK(cfg.defaultRange == kRange5Y);
    CHECK(cfg.insetRange == kRange5Y);
    CHECK(cfg.theme == ThemeMode::Dark);
    CHECK(cfg.startMinimized);
    CHECK_FALSE(cfg.minimizeToTray);
    CHECK(cfg.urlTemplate == L"https://example.test/{symbol}?r={range}&i={interval}");
    CHECK(cfg.quoteUrlTemplate.empty());

    REQUIRE(cfg.stockCount == 2);
    CHECK(cfg.stocks[0].symbol == L"RY.TO");
    CHECK(cfg.stocks[0].name == L"Royal Bank of Canada");
    CHECK(cfg.stocks[0].holding.qty == Approx(100.0));
    CHECK(cfg.stocks[0].holding.cost == Approx(250.5));
    CHECK(cfg.stocks[1].symbol == L"DOL.TO");
    CHECK(cfg.stocks[1].name == L"DOL.TO");        // blank name falls back to symbol
    CHECK(cfg.stocks[1].alert.above == 0.0);
    CHECK(cfg.stocks[1].alert.below == Approx(150.0));
}

TEST_CASE("LoadConfig rejects a file without stocks or a bad template") {
    TempIni ini;
    Config cfg;
    std::wstring err;
    ini.Write("[settings]\r\nrefresh_seconds=60\r\n");
    CHECK_FALSE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(err.find(L"No stocks") != std::wstring::npos);

    ini.Write("[settings]\r\nurl_template=https://x/no-placeholder\r\n[stocks]\r\nA=A\r\n");
    CHECK_FALSE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(err.find(L"{symbol}") != std::wstring::npos);

    CHECK_FALSE(LoadConfig(L"C:\\does\\not\\exist\\x.cfg", L"", cfg, err));
}

TEST_CASE("Write/Delete/Reorder round-trip through the file") {
    TempIni ini;
    ini.Write(kIni);
    Config cfg;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));

    StockEntry td;
    td.symbol = L"TD.TO";
    td.name   = L"Toronto-Dominion Bank";
    td.holding = { 10.0, 80.0 };
    td.alert   = { 95.0, 0.0 };
    REQUIRE(WriteStockEntry(cfg, td, err));
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(cfg.stockCount == 3);
    CHECK(cfg.stocks[2].symbol == L"TD.TO");
    CHECK(cfg.stocks[2].holding.qty == Approx(10.0));
    CHECK(cfg.stocks[2].alert.above == Approx(95.0));

    // Move TD.TO to the front and rewrite the section.
    std::swap(cfg.stocks[0], cfg.stocks[2]);
    REQUIRE(WriteStockOrder(cfg, err));
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(cfg.stockCount == 3);
    CHECK(cfg.stocks[0].symbol == L"TD.TO");
    CHECK(cfg.stocks[2].symbol == L"RY.TO");
    CHECK(cfg.stocks[2].holding.qty == Approx(100.0));  // holdings survive a reorder

    REQUIRE(DeleteStockEntry(cfg, L"TD.TO", err));
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.stockCount == 2);
    CHECK(cfg.stocks[0].symbol == L"DOL.TO");

    // Clearing a holding removes the key.
    REQUIRE(WriteHolding(ini.path, L"RY.TO", Holding{}, err));
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.stocks[1].holding.qty == 0.0);
}

TEST_CASE("View state round-trips") {
    TempIni ini;
    ini.Write(kIni);
    ViewState s;
    s.hasWindow = true;
    s.window    = { 10, 20, 810, 620 };
    s.maximized = true;
    s.range     = kRange5Y;
    s.candles   = true;
    s.rsi       = true;
    s.inset     = false;
    s.weekBreaks = false;
    s.selected  = L"DOL.TO";
    std::wstring err;
    ViewState fresh;
    LoadViewState(ini.path, fresh);
    CHECK(fresh.weekBreaks);                  // on when nothing is saved yet
    REQUIRE(SaveViewState(ini.path, s, err));
    ViewState back;
    LoadViewState(ini.path, back);
    CHECK_FALSE(back.weekBreaks);
    CHECK(back.hasWindow);
    CHECK(back.window.left == 10);
    CHECK(back.window.right == 810);
    CHECK(back.window.bottom == 620);
    CHECK(back.maximized);
    CHECK(back.range == kRange5Y);
    CHECK(back.candles);
    CHECK_FALSE(back.compare);
    CHECK(back.rsi);
    CHECK_FALSE(back.inset);
    CHECK(back.selected == L"DOL.TO");

    // Saved settings do not disturb LoadConfig.
    Config cfg;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.stockCount == 2);
}

TEST_CASE("NormalizeSymbol and NormalizeName") {
    std::wstring s = L"  td.to ";
    std::wstring err;
    REQUIRE(NormalizeSymbol(s, err));
    CHECK(s == L"TD.TO");
    s = L"brk-b";
    REQUIRE(NormalizeSymbol(s, err));
    CHECK(s == L"BRK-B");
    s = L"^gsptse";
    REQUIRE(NormalizeSymbol(s, err));
    CHECK(s == L"^GSPTSE");
    s = L"ab c";
    CHECK_FALSE(NormalizeSymbol(s, err));
    s = L"";
    CHECK_FALSE(NormalizeSymbol(s, err));
    s = L"A=B;C";
    CHECK_FALSE(NormalizeSymbol(s, err));
    s = std::wstring(40, L'A');
    CHECK_FALSE(NormalizeSymbol(s, err));

    CHECK(NormalizeName(L"  Royal\r\nBank  ", L"X") == L"RoyalBank");
    CHECK(NormalizeName(L"   ", L"FALLBACK") == L"FALLBACK");
    CHECK(NormalizeName(std::wstring(100, L'n'), L"X").size() == 63);
}

TEST_CASE("Watch lists: create, switch, rename, delete; shared holdings survive") {
    TempIni ini;
    ini.Write(kIni);
    Config cfg;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.listCount == 1);
    CHECK(cfg.listName.empty());

    REQUIRE(CreateList(ini.path, L"Banks", err));
    REQUIRE(LoadConfig(ini.path, L"Banks", cfg, err));
    CHECK(cfg.listCount == 2);
    CHECK(cfg.lists[1] == L"Banks");
    CHECK(cfg.listName == L"Banks");
    CHECK(cfg.stockCount == 0);          // a new named list starts empty

    StockEntry ry;
    ry.symbol = L"RY.TO";
    ry.name   = L"Royal Bank";
    ry.currency = L"cad";
    REQUIRE(WriteStockEntry(cfg, ry, err));
    REQUIRE(LoadConfig(ini.path, L"Banks", cfg, err));
    REQUIRE(cfg.stockCount == 1);
    CHECK(cfg.stocks[0].holding.qty == Approx(100.0));   // holding is shared by symbol
    CHECK(cfg.stocks[0].currency == L"CAD");

    // Removing RY.TO from Banks must keep its holding: it is still in the default list.
    REQUIRE(DeleteStockEntry(cfg, L"RY.TO", err));
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.stocks[0].symbol == L"RY.TO");
    CHECK(cfg.stocks[0].holding.qty == Approx(100.0));

    REQUIRE(RenameList(ini.path, L"Banks", L"Big Five", err));
    REQUIRE(LoadConfig(ini.path, L"Big Five", cfg, err));
    CHECK(cfg.listName == L"Big Five");
    CHECK(cfg.listCount == 2);

    REQUIRE(DeleteList(ini.path, L"Big Five", err));
    REQUIRE(LoadConfig(ini.path, L"Big Five", cfg, err));   // unknown list falls back
    CHECK(cfg.listName.empty());
    CHECK(cfg.listCount == 1);
}

TEST_CASE("MoveStockToList moves a ticker and keeps its shared data") {
    TempIni ini;
    ini.Write(kIni);
    Config cfg;
    std::wstring err;
    REQUIRE(CreateList(ini.path, L"Banks", err));
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(cfg.stockCount == 2);

    // Default -> Banks: gone from the default list, at the end of Banks, holding intact.
    CHECK(MoveStockToList(cfg, L"RY.TO", L"Banks", err) == MoveResult::Moved);
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(cfg.stockCount == 1);
    CHECK(cfg.stocks[0].symbol == L"DOL.TO");
    REQUIRE(LoadConfig(ini.path, L"Banks", cfg, err));
    REQUIRE(cfg.stockCount == 1);
    CHECK(cfg.stocks[0].symbol == L"RY.TO");
    CHECK(cfg.stocks[0].name == L"Royal Bank of Canada");
    CHECK(cfg.stocks[0].holding.qty == Approx(100.0));

    // The active list and an unknown list are refused, and nothing changes.
    CHECK(MoveStockToList(cfg, L"RY.TO", L"Banks", err) == MoveResult::Failed);
    CHECK(MoveStockToList(cfg, L"RY.TO", L"Nope", err) == MoveResult::Failed);
    REQUIRE(LoadConfig(ini.path, L"Banks", cfg, err));
    CHECK(cfg.stockCount == 1);

    // A symbol the target already has is only taken out of the source.
    StockEntry dol;
    dol.symbol = L"DOL.TO";
    dol.name   = L"Dollarama";
    REQUIRE(WriteStockEntry(cfg, dol, err));
    REQUIRE(LoadConfig(ini.path, L"Banks", cfg, err));
    CHECK(MoveStockToList(cfg, L"DOL.TO", L"", err) == MoveResult::AlreadyThere);
    REQUIRE(LoadConfig(ini.path, L"Banks", cfg, err));
    REQUIRE(cfg.stockCount == 1);
    CHECK(cfg.stocks[0].symbol == L"RY.TO");
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    REQUIRE(cfg.stockCount == 1);
    CHECK(cfg.stocks[0].symbol == L"DOL.TO");
    CHECK(cfg.stocks[0].alert.below == Approx(150.0));   // still listed, so its alert survives
}

TEST_CASE("MoveStockToList refuses a full target list") {
    TempIni ini;
    ini.Write(kIni);
    Config cfg;
    std::wstring err;
    REQUIRE(CreateList(ini.path, L"Full", err));
    REQUIRE(LoadConfig(ini.path, L"Full", cfg, err));
    for (size_t i = 0; i < kMaxStocks; ++i) {
        StockEntry e;
        e.symbol = L"S" + std::to_wstring(i);
        e.name   = e.symbol;
        REQUIRE(WriteStockEntry(cfg, e, err));
    }
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(MoveStockToList(cfg, L"RY.TO", L"Full", err) == MoveResult::Failed);
    CHECK(err.find(L"already holds") != std::wstring::npos);
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.stockCount == 2);   // the source is untouched
}

TEST_CASE("NormalizeCurrency and NormalizeListName") {
    std::wstring c = L" usd ";
    std::wstring err;
    REQUIRE(NormalizeCurrency(c, err));
    CHECK(c == L"USD");
    c = L"";
    REQUIRE(NormalizeCurrency(c, err));   // blank = no override
    c = L"US";
    CHECK_FALSE(NormalizeCurrency(c, err));
    c = L"U$D";
    CHECK_FALSE(NormalizeCurrency(c, err));

    std::wstring n = L"  Big Five ";
    REQUIRE(NormalizeListName(n, err));
    CHECK(n == L"Big Five");
    n = L"a.b";
    CHECK_FALSE(NormalizeListName(n, err));
    n = std::wstring(30, L'x');
    CHECK_FALSE(NormalizeListName(n, err));
    n = L"";
    CHECK_FALSE(NormalizeListName(n, err));
}

TEST_CASE("portfolio_currency and news template are read") {
    TempIni ini;
    ini.Write("[settings]\r\nportfolio_currency=usd\r\nnews_url_template=\r\n[stocks]\r\nA=A\r\n");
    Config cfg;
    std::wstring err;
    REQUIRE(LoadConfig(ini.path, L"", cfg, err));
    CHECK(cfg.portfolioCurrency == L"USD");
    CHECK(cfg.newsUrlTemplate.empty());
    ini.Write("[settings]\r\nnews_url_template=https://x/no-placeholder\r\n[stocks]\r\nA=A\r\n");
    CHECK_FALSE(LoadConfig(ini.path, L"", cfg, err));
}

TEST_CASE("data folder: pointer round-trips and the copy leaves the per-PC sections behind") {
    TempIni local;
    local.Write("[settings]\r\ntheme=dark\r\n[stocks]\r\nRY.TO=Royal Bank\r\n"
                "[holdings]\r\nRY.TO=10,100\r\n[state]\r\nselected=RY.TO\r\n");
    std::wstring err;
    CHECK(ReadDataFolder(local.path).empty());
    REQUIRE(WriteDataFolder(local.path, L"C:\\Some Folder\\", err));
    CHECK(ReadDataFolder(local.path) == L"C:\\Some Folder");   // trailing separator dropped
    CHECK(ConfigPathIn(L"C:\\Some Folder") == L"C:\\Some Folder\\stocktool.cfg");
    CHECK(ConfigPathIn(L"C:\\") == L"C:\\stocktool.cfg");

    // A scratch folder beside the temp file.
    const std::wstring folder = local.path + L".dir";
    REQUIRE(CreateDirectoryW(folder.c_str(), nullptr));
    const std::wstring shared = ConfigPathIn(folder);
    REQUIRE(CopyConfigToFolder(local.path, folder, err));
    Config cfg;
    REQUIRE(LoadConfig(shared, L"", cfg, err));
    CHECK(cfg.stockCount == 1);
    CHECK(cfg.theme == ThemeMode::Dark);
    ViewState st;
    LoadViewState(shared, st);
    CHECK(st.selected.empty());                  // [state] stayed on this PC
    CHECK(ReadDataFolder(shared).empty());       // and so did [location]
    CHECK_FALSE(CopyConfigToFolder(local.path, folder, err));   // never over an existing config

    // Writes are counted, and the file's stamp moves with them.
    const uint32_t before = ConfigWriteCount();
    REQUIRE(WriteSetting(shared, L"theme", L"light", err));
    CHECK(ConfigWriteCount() != before);
    CHECK(FileStamp(shared) != 0);
    CHECK(FileStamp(folder + L"\\missing.cfg") == 0);

    DeleteFileW(shared.c_str());
    RemoveDirectoryW(folder.c_str());
    CHECK(WriteDataFolder(local.path, L"", err));
    CHECK(ReadDataFolder(local.path).empty());
}

TEST_CASE("data folder: Dropbox conflicted copies are found, other files are not") {
    TempIni anchor;
    const std::wstring folder = anchor.path + L".dir";
    REQUIRE(CreateDirectoryW(folder.c_str(), nullptr));
    const wchar_t* files[] = {
        L"stocktool.cfg",                                                  // the real one
        L"stocktool (REVISION-PC's conflicted copy 2026-12-03).cfg",       // found
        L"portfolio-history (LEGION-BG's conflicted copy 2026-12-04).csv", // found
        L"notes (X's conflicted copy 2026-12-03).md",                      // someone else's file
        L"stocktool (X's conflicted copy 2026-12-03).cfg.bak",             // not a .cfg
    };
    for (const wchar_t* f : files) {
        std::ofstream(folder + L"\\" + f) << "x";
    }
    std::array<std::wstring, 8> found{};
    REQUIRE(FindConflictedCopies(folder, found.data(), found.size()) == 2);
    const bool cfgFirst = found[0].rfind(L"stocktool (", 0) == 0;
    CHECK(found[cfgFirst ? 0 : 1] == L"stocktool (REVISION-PC's conflicted copy 2026-12-03).cfg");
    CHECK(found[cfgFirst ? 1 : 0] == L"portfolio-history (LEGION-BG's conflicted copy 2026-12-04).csv");
    CHECK(FindConflictedCopies(folder, found.data(), 1) == 1);          // capped
    CHECK(FindConflictedCopies(folder + L"\\nope", found.data(), found.size()) == 0);

    for (const wchar_t* f : files) {
        DeleteFileW((folder + L"\\" + f).c_str());
    }
    CHECK(RemoveDirectoryW(folder.c_str()));
}
