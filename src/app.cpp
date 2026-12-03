#include "app.h"

#include "brokerimport.h"
#include "dialogs.h"
#include "history.h"
#include "help.h"
#include "resource.h"
#include "textfmt.h"
#include "updater.h"
#include "weeklywnd.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <cassert>
#include <cmath>
#include <ctime>
#include <limits>

namespace st {
namespace {

using namespace Gdiplus;

constexpr wchar_t kClassName[] = L"StockToolMainWindow";

#define ST_WIDE_(s) L##s
#define ST_WIDE(s)  ST_WIDE_(s)
constexpr wchar_t kVersionText[] = ST_WIDE(STOCKTOOL_VERSION);
constexpr wchar_t kWindowTitle[] = L"StockTool v" ST_WIDE(STOCKTOOL_VERSION);

// Child-control IDs (menu commands are IDM_* from resource.h, 1000+).
constexpr int IDC_LIST       = 100;
constexpr int IDC_TABS       = 101;
constexpr int IDC_RANGE_BASE = 200;   // + range index
constexpr int IDC_REFRESH    = 301;
constexpr int IDC_ADD        = 302;
constexpr int IDC_REMOVE     = 303;
constexpr int IDC_RELOAD     = 304;

// Toolbar: one toggle per View-menu command that changes the plot. The
// buttons use the menu command IDs, so one handler serves both.
struct ToolSpec { int id; const wchar_t* label; int widthDip; const wchar_t* tip; };
constexpr std::array<ToolSpec, 10> kTools = {{
    { IDM_CANDLES,   L"Candles",   70, L"Candlesticks instead of a line\r\n"
                                       L"Each candle is one bar's open, high, low and close." },
    { IDM_COMPARE,   L"Compare",   72, L"Compare every ticker in this list\r\n"
                                       L"Each one as percentage change over the selected range." },
    { IDM_SMA20,     L"SMA 20",    62, L"20-bar simple moving average\r\n"
                                       L"About a trading month: smooths out day-to-day noise." },
    { IDM_SMA50,     L"SMA 50",    62, L"50-bar simple moving average\r\n"
                                       L"About a quarter. The 20 crossing above it is the 'golden cross'." },
    { IDM_BOLLINGER, L"Bollinger", 76, L"Bollinger bands (20 bars, 2 standard deviations)\r\n"
                                       L"A volatility envelope: wide when the stock is volatile, tight when it is quiet." },
    { IDM_RSI,       L"RSI",       50, L"Relative strength index (14), in its own pane\r\n"
                                       L"Momentum from 0 to 100: above 70 is overbought, below 30 oversold." },
    { IDM_INSET,     L"Inset",     58, L"Trend inset\r\n"
                                       L"A small long-range chart in the corner. Drag it anywhere inside the plot." },
    { IDM_NEWS,      L"News",      58, L"Headlines pane\r\n"
                                       L"Latest news for the selected ticker. Click a headline to open it in your browser." },
    { IDM_BENCHMARK, L"Bench",     58, nullptr },   // names the configured index, so built at display time
    { IDM_PORTFOLIO, L"History",   62, L"Portfolio history\r\n"
                                       L"This list's value over time, with its cost base and the benchmark.\r\n"
                                       L"Recorded once a day while StockTool is running." },
}};

// One line per range button, in kRanges order.
constexpr std::array<const wchar_t*, 8> kRangeTips = {{
    L"Today, in 5-minute bars (Ctrl+1)",
    L"The last five days, in 15-minute bars (Ctrl+2)",
    L"The last month, daily bars (Ctrl+3)",
    L"The last six months, daily bars (Ctrl+4)",
    L"Since the start of the year, daily bars (Ctrl+5)",
    L"The last year, daily bars (Ctrl+6)",
    L"The last five years, weekly bars (Ctrl+7)",
    L"Everything the provider has, monthly bars (Ctrl+8)",
}};
static_assert(kRangeTips.size() == kRanges.size(), "one tip per range button");

// Tips over painted regions rather than controls.
constexpr UINT_PTR kTipPortfolio = 1;
constexpr UINT_PTR kTipHeader    = 2;
static_assert(kTools.size() == App::kToolCount, "toolbar table and button array differ");

constexpr UINT     WM_APP_TRAY   = WM_APP + 10;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT_PTR kWatchTimer   = 2;      // looks for a change to the data folder's config
constexpr UINT     kWatchMs      = 3000;
constexpr UINT     kTrayId       = 1;
// An update leaves StockTool.exe.old and its staging folder; the old copy
// may still be exiting at start, so they are removed again a little later.
constexpr UINT_PTR kCleanUpTimer   = 3;
constexpr UINT     kCleanUpAfterMs = 15000;
constexpr UINT     WM_APP_UPDATE   = WM_APP + 12;   // + 1..10 are the fetcher's and the tray's, + 11 the weekly window's

// What Check for updates' worker threads hand back to the window.
struct UpdateResult {
    bool            ok = false;
    bool            staged = false;    // the download step (else the check)
    std::wstring    error;
    update::Release release;
    std::wstring    newExe;            // staged: the new exe, or the setup to run
};

// Layout constants in device-independent pixels.
constexpr int kMargin      = 10;
constexpr int kListW       = 250;
constexpr int kListItemH   = 44;
constexpr int kGroupHeaderH = 18;    // "Monitor" / "Watching", over the first row of each group
constexpr int kTabsH       = 26;
constexpr int kPortfolioBase = 46;   // label, total and the Day/Total line
constexpr int kPortfolioLine = 16;   // each optional line under it
constexpr int kToolbarH    = 26;
constexpr int kHeaderH     = 76;
constexpr int kButtonH     = 26;
constexpr int kRangeBtnW   = 46;
constexpr int kWideBtnW    = 84;
constexpr int kBtnGap      = 4;
constexpr int kNewsH       = 150;
constexpr int kNewsRowH    = 20;
constexpr int kStatsH      = 112;
constexpr int kStatusH     = 20;
constexpr int kListBtnGap  = 6;
constexpr int kMinWinW     = 960;
constexpr int kMinWinH     = 620;

constexpr DWORD  kDwmUseImmersiveDarkMode = 20;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

RectF ToRectF(const RECT& r) {
    return RectF(static_cast<REAL>(r.left), static_cast<REAL>(r.top),
                 static_cast<REAL>(r.right - r.left), static_cast<REAL>(r.bottom - r.top));
}

// Day number in exchange-local time, for "is this bar today's bar?" checks.
int64_t LocalDay(int64_t unixTime, int32_t gmtOffset) {
    return (unixTime + gmtOffset) / 86400;
}

std::wstring TimeNow() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    std::array<wchar_t, 32> b{};
    swprintf_s(b.data(), b.size(), L"%02u:%02u:%02u", t.wHour, t.wMinute, t.wSecond);
    return b.data();
}

int64_t UnixNow() {
    return static_cast<int64_t>(_time64(nullptr));
}

// This machine's offset from UTC right now, for showing exchange times locally.
int32_t LocalOffsetSec() {
    TIME_ZONE_INFORMATION tz{};
    const DWORD kind = GetTimeZoneInformation(&tz);
    LONG bias = tz.Bias;   // minutes, UTC = local + bias
    if (kind == TIME_ZONE_ID_DAYLIGHT) { bias += tz.DaylightBias; }
    else if (kind == TIME_ZONE_ID_STANDARD) { bias += tz.StandardBias; }
    return static_cast<int32_t>(-bias * 60);
}

bool SameSymbol(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

// True when a refreshed fetch would draw exactly what is already on screen,
// so the (expensive) chart re-render can be skipped.
bool SameBars(const QuoteData& a, const QuoteData& b) {
    if (a.valid != b.valid || a.error != b.error) { return false; }
    if (!a.valid) { return true; }
    const Series& x = a.series;
    const Series& y = b.series;
    if (x.count != y.count || a.meta.price != b.meta.price || a.meta.marketTime != b.meta.marketTime ||
        a.dividendCount != b.dividendCount) { return false; }
    if (x.count == 0) { return true; }
    const Candle& xl = x.pts[x.count - 1];
    const Candle& yl = y.pts[y.count - 1];
    return x.pts[0].time == y.pts[0].time && xl.time == yl.time && xl.close == yl.close &&
           xl.high == yl.high && xl.low == yl.low && xl.volume == yl.volume;
}

Font MakeFont(float pt, float scale, INT style = FontStyleRegular) {
    return Font(L"Segoe UI", FontPx(pt, scale), style, UnitPixel);
}

// CSV helpers: RFC 4180 quoting, UTF-8 output.
std::string Utf8(const std::wstring& s) {
    if (s.empty()) { return {}; }
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) { return {}; }
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string CsvField(const std::wstring& s) {
    std::wstring q;
    q.reserve(s.size() + 2);
    bool needQuotes = false;
    for (wchar_t c : s) {
        if (c == L'"') { q += L'"'; needQuotes = true; }
        if (c == L',' || c == L'\n' || c == L'\r') { needQuotes = true; }
        q += c;
    }
    return Utf8(needQuotes ? L"\"" + q + L"\"" : q);
}

std::string CsvNum(double v, int decimals) {
    if (!std::isfinite(v)) { return {}; }
    std::array<char, 64> b{};
    sprintf_s(b.data(), b.size(), "%.*f", decimals, v);
    return b.data();
}

} // namespace

App::~App() {
    StopUpdateThread();
    fetcher_.Stop();
    if (trayAdded_) { Shell_NotifyIconW(NIM_DELETE, &tray_); }
    FreeBackBuffer();
    if (chartDC_ != nullptr) {
        SelectObject(chartDC_, chartOld_);
        DeleteDC(chartDC_);
    }
    if (chartBmp_ != nullptr)   { DeleteObject(chartBmp_); }
    if (hUiFont_ != nullptr)    { DeleteObject(hUiFont_); }
    if (hBgBrush_ != nullptr)   { DeleteObject(hBgBrush_); }
    if (hListBrush_ != nullptr) { DeleteObject(hListBrush_); }
    if (hAccel_ != nullptr)     { DestroyAcceleratorTable(hAccel_); }
}

int App::Px(int dip) const {
    assert(scale_ > 0.0f);
    return static_cast<int>(std::lround(static_cast<float>(dip) * scale_));
}

// ---------------------------------------------------------------------------
// Creation / message loop

bool App::Create(HINSTANCE hInst, int nCmdShow, std::wstring& err) {
    assert(hInst != nullptr);
    hInst_ = hInst;

    if (!OpenConfig(err)) { return false; }
    state_.list = cfg_.listName;
    range_ = (state_.range < kRanges.size()) ? state_.range : cfg_.defaultRange;
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        if (SameSymbol(cfg_.stocks[i].symbol, state_.selected)) { selected_ = i; }
    }
    summaries_ = std::make_unique<std::array<QuoteData, kMaxStocks>>();
    charts_    = std::make_unique<std::array<QuoteData, kMaxStocks>>();
    insets_    = std::make_unique<std::array<QuoteData, kMaxStocks>>();
    incoming_  = std::make_unique<QuoteData>();
    quotes_    = std::make_unique<std::array<QuoteStats, kMaxStocks>>();
    news_      = std::make_unique<std::array<NewsCache, kMaxStocks>>();
    bench_     = std::make_unique<QuoteData>();
    history_   = std::make_unique<History>();
    LoadPortfolioHistory();
    theme_     = &ThemeFor(cfg_.theme == ThemeMode::Dark ||
                           (cfg_.theme == ThemeMode::System && SystemPrefersDark()));

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = &App::WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    // Large icon for Alt-Tab/taskbar, small one for the title bar; both scaled
    // from the multi-size .ico by the system.
    const int bigCx   = GetSystemMetrics(SM_CXICON);
    const int smallCx = GetSystemMetrics(SM_CXSMICON);
    wc.hIcon   = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                               bigCx, bigCx, LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                               smallCx, smallCx, LR_DEFAULTCOLOR));
    assert(wc.hIcon != nullptr && wc.hIconSm != nullptr);
    if (wc.hIcon == nullptr) { wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION); }
    wc.lpszClassName = kClassName;
    if (RegisterClassExW(&wc) == 0) {
        err = L"RegisterClassEx failed";
        return false;
    }

    hMenu_ = LoadMenuW(hInst, MAKEINTRESOURCEW(IDR_MAINMENU));
    assert(hMenu_ != nullptr);
    const float sysScale = static_cast<float>(GetDpiForSystem()) / 96.0f;
    const int w = static_cast<int>(1200.0f * sysScale);
    const int h = static_cast<int>(780.0f * sysScale);
    hwnd_ = CreateWindowExW(0, kClassName, kWindowTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                            CW_USEDEFAULT, CW_USEDEFAULT, w, h, nullptr, hMenu_, hInst, this);
    if (hwnd_ == nullptr) {
        err = L"CreateWindowEx failed";
        return false;
    }

    std::array<ACCEL, 8 + kRanges.size()> accel{};
    size_t n = 0;
    accel[n++] = { FVIRTKEY, VK_F5, static_cast<WORD>(IDM_REFRESH) };
    accel[n++] = { FVIRTKEY, VK_F1, static_cast<WORD>(IDM_HELP) };
    accel[n++] = { FVIRTKEY | FCONTROL, 'N', static_cast<WORD>(IDM_ADD) };
    accel[n++] = { FVIRTKEY | FCONTROL, 'F', static_cast<WORD>(IDM_ADD) };
    accel[n++] = { FVIRTKEY, VK_F2, static_cast<WORD>(IDM_EDIT) };
    accel[n++] = { FVIRTKEY | FCONTROL, VK_UP, static_cast<WORD>(IDM_MOVEUP) };
    accel[n++] = { FVIRTKEY | FCONTROL, VK_DOWN, static_cast<WORD>(IDM_MOVEDOWN) };
    accel[n++] = { FVIRTKEY | FCONTROL, 'M', static_cast<WORD>(IDM_MONITOR) };
    for (size_t i = 0; i < kRanges.size(); ++i) {
        accel[n++] = { FVIRTKEY | FCONTROL, static_cast<WORD>('1' + i), static_cast<WORD>(IDM_RANGE_BASE + i) };
    }
    assert(n == accel.size());
    hAccel_ = CreateAcceleratorTableW(accel.data(), static_cast<int>(n));
    assert(hAccel_ != nullptr);

    ApplyStartupState(nCmdShow);
    return true;
}

// Restores saved placement and honours start_minimized / minimize_to_tray.
void App::ApplyStartupState(int nCmdShow) {
    assert(hwnd_ != nullptr);
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (state_.hasWindow && GetWindowPlacement(hwnd_, &wp)) {
        // Only trust a saved rectangle that still lands on a monitor.
        if (MonitorFromRect(&state_.window, MONITOR_DEFAULTTONULL) != nullptr) {
            wp.rcNormalPosition = state_.window;
            wp.showCmd          = SW_HIDE;
            SetWindowPlacement(hwnd_, &wp);
        }
    }
    int show = nCmdShow;
    if (cfg_.startMinimized)   { show = SW_SHOWMINNOACTIVE; }
    else if (state_.maximized) { show = SW_SHOWMAXIMIZED; }
    if (cfg_.startMinimized && cfg_.minimizeToTray) {
        show = SW_HIDE;  // tray only; the icon was added in OnCreate
        SetStatus(L"Started in the tray");
    }
    ShowWindow(hwnd_, show);
    if (show != SW_HIDE) { UpdateWindow(hwnd_); }
    WarnConflictedCopies();
}

// Once, at startup: a Dropbox "conflicted copy" in the data folder holds what
// one PC saved while another's save won, and StockTool never reads it, so say
// so until the user has merged and deleted it.
void App::WarnConflictedCopies() {
    if (dataFolder_.empty()) { return; }
    constexpr size_t kMaxShown = 8;
    std::array<std::wstring, kMaxShown> names{};
    const size_t n = FindConflictedCopies(dataFolder_, names.data(), names.size());
    if (n == 0) { return; }
    std::wstring text = L"Dropbox has kept " + std::to_wstring(n) +
        (n == 1 ? L" conflicted copy" : L" conflicted copies") + L" in StockTool's data folder,\n" + dataFolder_ +
        L"\n\n";
    for (size_t i = 0; i < n; ++i) { text += L"    " + names[i] + L"\n"; }
    text += L"\nTwo PCs saved at the same moment, and whatever is only in a copy is not shown here: "
            L"StockTool reads only stocktool.cfg and portfolio-history.csv. Compare each copy with that "
            L"file, carry across anything missing (or File > Reload config after editing it), then delete the copy.";
    SetStatus(L"Conflicted copies in the data folder: see " + dataFolder_);
    MessageBoxW(hwnd_, text.c_str(), L"StockTool", MB_ICONWARNING | MB_OK);
}

// ---------------------------------------------------------------------------
// Help > Check for updates

void App::StopUpdateThread() {
    updateCancel_ = true;
    if (updateThread_.joinable()) { updateThread_.join(); }
    // A result posted just before the join and not yet taken would leak.
    MSG m{};
    for (int i = 0; i < 4 && hwnd_ != nullptr && PeekMessageW(&m, hwnd_, WM_APP_UPDATE, WM_APP_UPDATE, PM_REMOVE); ++i) {
        delete reinterpret_cast<UpdateResult*>(m.lParam);
    }
}

void App::CheckForUpdates() {
    if (updateBusy_.load()) {
        SetStatus(L"Already checking for updates.");
        return;
    }
    if (updateThread_.joinable()) { updateThread_.join(); }   // the last one has finished
    SetStatus(L"Checking for updates...");
    updateBusy_ = true;
    updateCancel_ = false;
    HWND h = hwnd_;
    updateThread_ = std::thread([this, h] {
        auto r = std::make_unique<UpdateResult>();
        r->ok = updater::CheckLatest(r->release, r->error);
        UpdateResult* p = r.release();
        if (!PostMessageW(h, WM_APP_UPDATE, 0, reinterpret_cast<LPARAM>(p))) { delete p; }   // window gone
        updateBusy_ = false;
    });
}

void App::OnUpdateResult(LPARAM lp) {
    std::unique_ptr<UpdateResult> r(reinterpret_cast<UpdateResult*>(lp));
    assert(r != nullptr);
    if (!r->ok) {
        SetStatus(r->staged ? L"Not updated." : L"Could not check for updates.");
        MessageBoxW(hwnd_, r->error.c_str(), L"Check for updates", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring version = update::VersionText(r->release.version);
    const bool installed = updater::IsInstalledCopy();
    if (r->staged && installed) {
        updater::RequestSetup(r->newExe);   // wWinMain runs it once this window has closed
        SetStatus(L"Installing StockTool " + version + L".");
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return;
    }
    if (r->staged) {
        std::wstring error;
        if (!updater::Swap(r->newExe, error)) {
            SetStatus(L"Not updated.");
            MessageBoxW(hwnd_, error.c_str(), L"Check for updates", MB_OK | MB_ICONWARNING);
            return;
        }
        updater::RequestRestart(true);   // wWinMain starts the new exe once this one has closed
        SetStatus(L"StockTool " + version + L" is in place. Restarting.");
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return;
    }
    update::Version current;
    const bool known = update::ParseVersion(kVersionText, current);
    assert(known);
    if (known && !update::Newer(r->release.version, current)) {
        SetStatus(L"StockTool is up to date.");
        const std::wstring t = std::wstring(L"StockTool ") + kVersionText + L" is the latest version.";
        MessageBoxW(hwnd_, t.c_str(), L"Check for updates", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring missing;
    if (update::AssetFor(r->release, installed, missing).empty()) {
        SetStatus(L"Not updated.");
        MessageBoxW(hwnd_, missing.c_str(), L"Check for updates", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring notes = update::ShortNotes(r->release.notes, 800);
    const std::wstring ask = L"StockTool " + version + L" is available (this is " + kVersionText + L").\n\n" +
                             (notes.empty() ? std::wstring() : notes + L"\n\n") +
                             (installed ? L"Download and install it now? StockTool closes, Setup installs the new "
                                          L"version, and StockTool starts again when it is done."
                                        : L"Download it and restart StockTool now? Only StockTool.exe is replaced; "
                                          L"stocktool.cfg is left as it is.");
    if (MessageBoxW(hwnd_, ask.c_str(), L"Check for updates", MB_YESNO | MB_ICONQUESTION) != IDYES) {
        SetStatus(L"Not updated.");
        return;
    }
    SetStatus(L"Downloading StockTool " + version + L"...");
    if (updateThread_.joinable()) { updateThread_.join(); }   // the check posted its result just before it ended
    updateBusy_ = true;
    updateCancel_ = false;
    HWND h = hwnd_;
    const update::Release release = r->release;
    updateThread_ = std::thread([this, h, release, installed] {
        auto s = std::make_unique<UpdateResult>();
        s->staged = true;
        s->release = release;
        s->ok = updater::Stage(release, installed, updateCancel_, s->newExe, s->error);
        UpdateResult* p = s.release();
        if (!PostMessageW(h, WM_APP_UPDATE, 0, reinterpret_cast<LPARAM>(p))) { delete p; }   // window gone
        updateBusy_ = false;
    });
}

int App::Run() {
    assert(hwnd_ != nullptr);
    MSG msg{};
    // Message pump: runs until WM_QUIT.
    for (;;) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r == 0)  { break; }
        if (r == -1) { return 1; }
        // Main-window shortcuts only for the main window: F5 or Ctrl+1 in the weekly window is its own.
        const bool ours = msg.hwnd == hwnd_ || IsChild(hwnd_, msg.hwnd) != FALSE;
        if (ours && hAccel_ != nullptr && TranslateAcceleratorW(hwnd_, hAccel_, &msg) != 0) { continue; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<App*>(cs->lpCreateParams);
        assert(self != nullptr);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self == nullptr) { return DefWindowProcW(hwnd, msg, wp, lp); }
    return self->Handle(msg, wp, lp);
}

LRESULT App::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:       OnCreate();  return 0;
    case WM_CLOSE:        SaveState(); DestroyWindow(hwnd_); return 0;
    case WM_QUERYENDSESSION: SaveState(); return TRUE;
    case WM_DESTROY:      OnDestroy(); return 0;
    case WM_SIZE:         OnSize(wp);  return 0;
    case WM_PAINT:        OnPaint();   return 0;
    case WM_ERASEBKGND:   return 1;
    case WM_COMMAND:      OnCommand(LOWORD(wp), HIWORD(wp)); return 0;
    case WM_NOTIFY:       return OnNotify(reinterpret_cast<const NMHDR*>(lp));
    case WM_CONTEXTMENU:  OnContextMenu(reinterpret_cast<HWND>(wp), GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
    case WM_TIMER:
        if (wp == kRefreshTimer)    { OnTimer(); }
        else if (wp == kWatchTimer) { OnWatchConfig(); }
        else if (wp == kCleanUpTimer) {
            KillTimer(hwnd_, kCleanUpTimer);
            if (!updateBusy_.load()) { updater::CleanUp(updater::IsInstalledCopy()); }
        }
        return 0;
    case WM_MOUSEMOVE:    OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), (wp & MK_LBUTTON) != 0); return 0;
    case WM_MOUSELEAVE:   OnMouseLeave(); return 0;
    case WM_LBUTTONDOWN:  OnLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
    case WM_LBUTTONUP:    OnLButtonUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && OnSetCursor()) { return TRUE; }
        break;
    case WM_DPICHANGED:   OnDpiChanged(wp, lp); return 0;
    case WM_SETTINGCHANGE: OnSettingChange(lp); return 0;
    case WM_MEASUREITEM:  OnMeasureItem(reinterpret_cast<MEASUREITEMSTRUCT*>(lp)); return TRUE;
    case WM_DRAWITEM:     OnDrawItem(reinterpret_cast<const DRAWITEMSTRUCT*>(lp)); return TRUE;
    case WM_INITMENUPOPUP: {  // the menu bar's Ticker menu and the right-click copy of it
        const bool on = HasStocks() && cfg_.stocks[selected_].monitored;
        CheckMenuItem(hMenu_, IDM_MONITOR, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
        return 0;
    }
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC:
        SetBkColor(reinterpret_cast<HDC>(wp), theme_->bgRef);
        SetTextColor(reinterpret_cast<HDC>(wp), theme_->textRef);
        return reinterpret_cast<LRESULT>(hBgBrush_);
    case WM_CTLCOLORLISTBOX:
        SetBkColor(reinterpret_cast<HDC>(wp), theme_->listBgRef);
        return reinterpret_cast<LRESULT>(hListBrush_);
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = Px(kMinWinW);
        mmi->ptMinTrackSize.y = Px(kMinWinH);
        return 0;
    }
    case WM_APP_TRAY:          OnTray(lp, wp); return 0;
    case WM_APP_SUMMARY_READY: OnSummaryReady(static_cast<size_t>(wp)); return 0;
    case WM_APP_CHART_READY:   OnChartReady(static_cast<size_t>(wp), static_cast<size_t>(lp)); return 0;
    case WM_APP_INSET_READY:   OnInsetReady(static_cast<size_t>(wp), static_cast<size_t>(lp)); return 0;
    case WM_APP_QUOTE_READY:   OnQuoteReady(); return 0;
    case WM_APP_FX_READY:      OnFxReady(); return 0;
    case WM_APP_NEWS_READY:    OnNewsReady(static_cast<size_t>(wp)); return 0;
    case WM_APP_BENCH_READY:   OnBenchReady(static_cast<size_t>(lp)); return 0;
    case WM_APP_BACKOFF:       OnBackoff(static_cast<size_t>(wp)); return 0;
    case WM_APP_WEEKLY_CLOSED: SyncViewMenu(); return 0;
    case WM_APP_UPDATE:        OnUpdateResult(lp); return 0;
    default: break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Setup

void App::OnCreate() {
    scale_ = static_cast<float>(GetDpiForWindow(hwnd_)) / 96.0f;
    CreateFonts();
    CreateControls();
    ApplyTheme();
    SyncViewMenu();
    RebuildListMenu();
    Layout();

    tray_.cbSize           = sizeof(tray_);
    tray_.hWnd             = hwnd_;
    tray_.uID              = kTrayId;
    tray_.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray_.uCallbackMessage = WM_APP_TRAY;
    tray_.hIcon            = static_cast<HICON>(LoadImageW(hInst_, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                                           GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                           LR_DEFAULTCOLOR));
    wcscpy_s(tray_.szTip, kWindowTitle);
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &tray_) != FALSE;
    if (trayAdded_) {
        tray_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &tray_);
    }

    std::wstring err;
    if (!fetcher_.Start(hwnd_, cfg_, err)) {
        SetStatus(err);
        return;
    }
    weekly_ = std::make_unique<WeeklyWindow>(hInst_, fetcher_);
    RequestAllSummaries();
    RequestQuotes();
    if (HasStocks()) {
        RequestChart(true);
        RequestInset(true);
        RequestNews(true);
    }
    RequestBench();
    SetTimer(hwnd_, kRefreshTimer, cfg_.refreshSeconds * 1000u, nullptr);
    if (!dataFolder_.empty()) { SetTimer(hwnd_, kWatchTimer, kWatchMs, nullptr); }
    updater::CleanUp(updater::IsInstalledCopy());   // what an update left, if anything
    SetTimer(hwnd_, kCleanUpTimer, kCleanUpAfterMs, nullptr);
    RememberConfigStamp();
    SetStatus(startupNote_.empty()
                  ? L"Loading " + std::to_wstring(cfg_.stockCount) + L" symbols from " + cfg_.path
                  : startupNote_);
}

void App::OnDestroy() {
    KillTimer(hwnd_, kRefreshTimer);
    KillTimer(hwnd_, kWatchTimer);
    KillTimer(hwnd_, kCleanUpTimer);
    StopUpdateThread();
    fetcher_.Stop();
    if (trayAdded_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_);
        trayAdded_ = false;
    }
    PostQuitMessage(0);
}

void App::SaveState() {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd_, &wp)) {
        state_.window    = wp.rcNormalPosition;
        state_.hasWindow = true;
        state_.maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
    }
    state_.range    = range_;
    state_.selected = (selected_ < cfg_.stockCount) ? cfg_.stocks[selected_].symbol : L"";
    state_.list     = cfg_.listName;
    std::wstring err;
    const bool ok = SaveViewState(localPath_, state_, err);   // this PC's file, never the shared one
    (void)ok;  // nothing useful to do at shutdown if the file is read-only
}

void App::CreateFonts() {
    if (hUiFont_ != nullptr) { DeleteObject(hUiFont_); }
    hUiFont_ = CreateFontW(-Px(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    assert(hUiFont_ != nullptr);
    const HWND controls[] = { hList_, hTabs_, hRefreshBtn_, hWeeklyBtn_, hAddBtn_, hRemoveBtn_, hReloadBtn_ };
    for (HWND h : controls) {
        if (h != nullptr) { SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(hUiFont_), TRUE); }
    }
    for (HWND h : hRangeBtns_) {
        if (h != nullptr) { SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(hUiFont_), TRUE); }
    }
    for (HWND h : hToolBtns_) {
        if (h != nullptr) { SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(hUiFont_), TRUE); }
    }
    if (hList_ != nullptr) {
        for (size_t row = 0; row < rows_.count; ++row) {
            SendMessageW(hList_, LB_SETITEMHEIGHT, static_cast<WPARAM>(row), static_cast<LPARAM>(ListRowHeight(row)));
        }
    }
}

void App::CreateControls() {
    auto button = [this](const wchar_t* text, DWORD style, int id) {
        HWND h = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                                 0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 hInst_, nullptr);
        assert(h != nullptr);
        return h;
    };

    hTabs_ = CreateWindowExW(0, WC_TABCONTROLW, nullptr, WS_CHILD | WS_TABSTOP | TCS_FOCUSNEVER,
                             0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TABS)),
                             hInst_, nullptr);
    assert(hTabs_ != nullptr);
    hList_ = CreateWindowExW(0, L"LISTBOX", nullptr,
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_BORDER | LBS_NOTIFY |
                                 LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                             0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIST)),
                             hInst_, nullptr);
    assert(hList_ != nullptr);
    const BOOL subclassed = SetWindowSubclass(hList_, ListSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    assert(subclassed != FALSE);
    (void)subclassed;
    RebuildList();
    RebuildTabs();

    for (size_t i = 0; i < kRanges.size(); ++i) {
        hRangeBtns_[i] = button(kRanges[i].label, BS_AUTORADIOBUTTON | BS_PUSHLIKE | (i == 0 ? WS_GROUP : 0),
                                IDC_RANGE_BASE + static_cast<int>(i));
    }
    SendMessageW(hRangeBtns_[range_], BM_SETCHECK, BST_CHECKED, 0);
    for (size_t i = 0; i < kTools.size(); ++i) {
        hToolBtns_[i] = button(kTools[i].label, WS_GROUP | BS_AUTOCHECKBOX | BS_PUSHLIKE, kTools[i].id);
    }
    hRefreshBtn_ = button(L"Refresh (F5)", WS_GROUP | BS_PUSHBUTTON, IDC_REFRESH);
    hWeeklyBtn_  = button(L"Weekly 3D", WS_GROUP | BS_AUTOCHECKBOX | BS_PUSHLIKE, IDM_WEEKLY);
    hAddBtn_     = button(L"Add…", WS_GROUP | BS_PUSHBUTTON, IDC_ADD);
    hRemoveBtn_  = button(L"Remove", BS_PUSHBUTTON, IDC_REMOVE);
    hReloadBtn_  = button(L"Reload cfg", BS_PUSHBUTTON, IDC_RELOAD);
    CreateFonts();  // apply font + item height to the controls just made
    CreateToolTips();
}

void App::CreateToolTips() {
    assert(hwnd_ != nullptr);
    hTips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                             CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                             hwnd_, nullptr, hInst_, nullptr);
    if (hTips_ == nullptr) { return; }   // tips are a nicety: carry on without them
    SendMessageW(hTips_, TTM_SETMAXTIPWIDTH, 0, Px(420));      // enables the line breaks below
    SendMessageW(hTips_, TTM_SETDELAYTIME, TTDT_INITIAL, 500);
    SendMessageW(hTips_, TTM_SETDELAYTIME, TTDT_AUTOPOP, 20000);

    for (size_t i = 0; i < kRanges.size(); ++i) { AddTip(hRangeBtns_[i], kRangeTips[i]); }
    for (size_t i = 0; i < kTools.size(); ++i) {
        // A null tip means the text depends on the config; those use a callback.
        if (kTools[i].tip != nullptr) { AddTip(hToolBtns_[i], kTools[i].tip); }
        else                          { AddTip(hToolBtns_[i], LPSTR_TEXTCALLBACKW); }
    }
    AddTip(hRefreshBtn_, L"Re-fetch every ticker now (F5)\r\n"
                         L"Prices also refresh on a timer; the status line says when.");
    AddTip(hWeeklyBtn_,  L"Weekly 3D window (open or close)\r\n"
                         L"The selected ticker's weeks side by side, to spot what repeats every week.");
    AddTip(hAddBtn_,     L"Add a ticker to this list (Ctrl+N)\r\n"
                         L"Search by company name or type a symbol. The dialog stays open for several.");
    AddTip(hRemoveBtn_,  L"Remove the selected ticker from this list\r\n"
                         L"Its holding and transactions are kept if it is still in another list.");
    AddTip(hReloadBtn_,  L"Re-read stocktool.cfg\r\n"
                         L"Picks up changes made by hand without restarting.");
    AddTip(hTabs_,       L"Watch lists\r\n"
                         L"Click a tab to switch. The List menu creates, renames and deletes lists.");
    AddTip(hList_,       L"Watch list\r\n"
                         L"Click to select a ticker, double-click (or F2) to edit it, "
                         L"right-click for the Ticker menu. Ctrl+M moves it between Monitor and Watching.\r\n"
                         L"Drag a ticker onto another list's tab to move it to that list.");
    AddAreaTip(kTipPortfolio, portfolioRect_);
    AddAreaTip(kTipHeader, headerRect_);
}

void App::AddTip(HWND ctrl, const wchar_t* text) {
    assert(hTips_ != nullptr && ctrl != nullptr && text != nullptr);
    TTTOOLINFOW ti{};
    ti.cbSize   = sizeof(ti);
    ti.uFlags   = TTF_IDISHWND | TTF_SUBCLASS;   // the tooltip relays the control's own mouse messages
    ti.hwnd     = hwnd_;
    ti.uId      = reinterpret_cast<UINT_PTR>(ctrl);
    ti.lpszText = const_cast<wchar_t*>(text);    // a literal, or LPSTR_TEXTCALLBACKW
    const LRESULT added = SendMessageW(hTips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    assert(added != FALSE);
    (void)added;
}

void App::AddAreaTip(UINT_PTR id, const RECT& rc) {
    assert(hTips_ != nullptr && id != 0);
    TTTOOLINFOW ti{};
    ti.cbSize   = sizeof(ti);
    ti.uFlags   = TTF_SUBCLASS;
    ti.hwnd     = hwnd_;
    ti.uId      = id;
    ti.rect     = rc;
    ti.lpszText = LPSTR_TEXTCALLBACKW;           // the figures change, so build the text on demand
    const LRESULT added = SendMessageW(hTips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    assert(added != FALSE);
    (void)added;
}

void App::UpdateAreaTips() {
    if (hTips_ == nullptr) { return; }
    const std::pair<UINT_PTR, RECT> areas[] = { { kTipPortfolio, portfolioRect_ }, { kTipHeader, headerRect_ } };
    for (const auto& area : areas) {
        TTTOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd   = hwnd_;
        ti.uId    = area.first;
        ti.rect   = area.second;   // an empty rect (hidden strip) simply never hits
        SendMessageW(hTips_, TTM_NEWTOOLRECT, 0, reinterpret_cast<LPARAM>(&ti));
    }
}

void App::RebuildList() {
    rows_ = BuildListRows(cfg_);   // first: adding a string asks OnMeasureItem for that row's height
    SendMessageW(hList_, LB_RESETCONTENT, 0, 0);
    for (size_t row = 0; row < rows_.count; ++row) {
        const std::wstring& symbol = cfg_.stocks[rows_.stockAt[row]].symbol;
        SendMessageW(hList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(symbol.c_str()));
    }
    if (selected_ >= cfg_.stockCount) { selected_ = 0; }
    if (HasStocks()) { SendMessageW(hList_, LB_SETCURSEL, static_cast<WPARAM>(rows_.rowOf[selected_]), 0); }
}

// The first row of a group also carries its heading. A list-box item cannot be
// 256 px or taller, which the heading would reach at 400 % scaling.
int App::ListRowHeight(size_t row) const {
    constexpr int kMaxItemPx = 255;
    const int dip = kListItemH + (rows_.HeaderAbove(row) ? kGroupHeaderH : 0);
    return min(Px(dip), kMaxItemPx);
}

// One tab per watch list; hidden while there is only the default list.
void App::RebuildTabs() {
    if (hTabs_ == nullptr) { return; }
    TabCtrl_DeleteAllItems(hTabs_);
    int active = 0;
    for (size_t i = 0; i < cfg_.listCount; ++i) {
        std::wstring label = cfg_.lists[i].empty() ? L"Watch list" : cfg_.lists[i];
        TCITEMW item{};
        item.mask    = TCIF_TEXT;
        item.pszText = label.data();
        TabCtrl_InsertItem(hTabs_, static_cast<int>(i), &item);
        if (SameSymbol(cfg_.lists[i], cfg_.listName)) { active = static_cast<int>(i); }
    }
    TabCtrl_SetCurSel(hTabs_, active);
    ShowWindow(hTabs_, cfg_.listCount > 1 ? SW_SHOW : SW_HIDE);
}

// The List menu ends with one radio item per watch list.
void App::RebuildListMenu() {
    HMENU menu = GetSubMenu(hMenu_, 3);
    assert(menu != nullptr);
    if (menu == nullptr) { return; }
    // Remove any previous list items (everything after the separator).
    for (int guard = 0; guard < static_cast<int>(kMaxLists) + 1; ++guard) {
        const int count = GetMenuItemCount(menu);
        if (count <= 4) { break; }
        DeleteMenu(menu, static_cast<UINT>(count - 1), MF_BYPOSITION);
    }
    UINT activeId = IDM_LIST_BASE;
    for (size_t i = 0; i < cfg_.listCount; ++i) {
        const std::wstring label = cfg_.lists[i].empty() ? L"Watch list" : cfg_.lists[i];
        const UINT id = IDM_LIST_BASE + static_cast<UINT>(i);
        AppendMenuW(menu, MF_STRING, id, label.c_str());
        if (SameSymbol(cfg_.lists[i], cfg_.listName)) { activeId = id; }
    }
    CheckMenuRadioItem(menu, IDM_LIST_BASE, IDM_LIST_BASE + static_cast<UINT>(kMaxLists), activeId, MF_BYCOMMAND);
    const bool named = !cfg_.listName.empty();
    EnableMenuItem(menu, IDM_LIST_RENAME, MF_BYCOMMAND | (named ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_LIST_DELETE, MF_BYCOMMAND | (named ? MF_ENABLED : MF_GRAYED));
    RebuildMoveToMenu();
    DrawMenuBar(hwnd_);
}

// Ticker > Move to list: one item per other list, ids IDM_MOVETO_BASE + list index.
void App::RebuildMoveToMenu() {
    HMENU ticker = GetSubMenu(hMenu_, 2);
    assert(ticker != nullptr);
    if (ticker == nullptr) { return; }
    HMENU moveTo = nullptr;
    const int items = GetMenuItemCount(ticker);
    for (int i = 0; i < items && i < 64; ++i) {
        HMENU sub = GetSubMenu(ticker, i);
        if (sub != nullptr) { moveTo = sub; break; }   // the Ticker menu's only submenu
    }
    assert(moveTo != nullptr);
    if (moveTo == nullptr) { return; }
    for (int guard = 0; guard < static_cast<int>(kMaxLists) + 1; ++guard) {
        if (GetMenuItemCount(moveTo) <= 0) { break; }
        DeleteMenu(moveTo, 0, MF_BYPOSITION);
    }
    size_t added = 0;
    for (size_t i = 0; i < cfg_.listCount; ++i) {
        if (SameSymbol(cfg_.lists[i], cfg_.listName)) { continue; }
        const std::wstring label = cfg_.lists[i].empty() ? L"Watch list" : cfg_.lists[i];
        AppendMenuW(moveTo, MF_STRING, IDM_MOVETO_BASE + static_cast<UINT>(i), label.c_str());
        ++added;
    }
    if (added == 0) {
        AppendMenuW(moveTo, MF_STRING | MF_GRAYED, IDM_MOVETO_BASE, L"(no other lists)");
    }
}

void App::Layout() {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    struct TipSync {   // whatever this function returns through, the tip regions follow
        App* app;
        ~TipSync() { app->UpdateAreaTips(); }
    } tipSync{ this };
    const int w = rc.right;
    const int h = rc.bottom;
    const int m = Px(kMargin);

    int top = m;
    const bool tabs = cfg_.listCount > 1;
    tabsRect_ = { m, top, m + Px(kListW), top + (tabs ? Px(kTabsH) : 0) };
    if (tabs) {
        MoveWindow(hTabs_, tabsRect_.left, tabsRect_.top, tabsRect_.right - tabsRect_.left,
                   tabsRect_.bottom - tabsRect_.top, TRUE);
        top = tabsRect_.bottom + Px(kListBtnGap);
    }
    const Portfolio totals = ComputePortfolio();
    const bool portfolio = totals.any;
    portfolioRect_ = { m, top, m + Px(kListW), top + PortfolioHeightFor(totals) };
    if (portfolio) { top = portfolioRect_.bottom + Px(kListBtnGap); }

    const int listBtnH = Px(kButtonH);
    listRect_ = { m, top, m + Px(kListW), h - m - listBtnH - Px(kListBtnGap) };
    MoveWindow(hList_, listRect_.left, listRect_.top,
               listRect_.right - listRect_.left, listRect_.bottom - listRect_.top, TRUE);
    const int listBtnY = h - m - listBtnH;
    const int listBtnW = (Px(kListW) - 2 * Px(kBtnGap)) / 3;
    MoveWindow(hAddBtn_, listRect_.left, listBtnY, listBtnW, listBtnH, TRUE);
    MoveWindow(hRemoveBtn_, listRect_.left + listBtnW + Px(kBtnGap), listBtnY, listBtnW, listBtnH, TRUE);
    MoveWindow(hReloadBtn_, listRect_.right - listBtnW, listBtnY, listBtnW, listBtnH, TRUE);

    const int rightX = listRect_.right + m;
    const int rightR = w - m;
    const int btnH = Px(kButtonH);

    // Toolbar across the top: the plot toggles.
    toolbarRect_ = { rightX, m, rightR, m + Px(kToolbarH) };
    int tx = rightX;
    for (size_t i = 0; i < kTools.size(); ++i) {
        MoveWindow(hToolBtns_[i], tx, toolbarRect_.top, Px(kTools[i].widthDip), btnH, TRUE);
        tx += Px(kTools[i].widthDip) + Px(kBtnGap);
    }

    headerRect_ = { rightX, toolbarRect_.bottom + Px(kListBtnGap), rightR, toolbarRect_.bottom + Px(kListBtnGap) + Px(kHeaderH) };

    const int btnY = headerRect_.bottom + Px(4);
    int x = rightX;
    for (size_t i = 0; i < kRanges.size(); ++i) {
        MoveWindow(hRangeBtns_[i], x, btnY, Px(kRangeBtnW), btnH, TRUE);
        x += Px(kRangeBtnW) + Px(kBtnGap);
    }
    MoveWindow(hRefreshBtn_, rightR - Px(kWideBtnW + 16), btnY, Px(kWideBtnW + 16), btnH, TRUE);
    MoveWindow(hWeeklyBtn_, rightR - Px(kWideBtnW + 16) - Px(kBtnGap) - Px(kWideBtnW), btnY, Px(kWideBtnW), btnH, TRUE);

    statusRect_ = { rightX, h - m - Px(kStatusH), rightR, h - m };
    statsRect_  = { rightX, statusRect_.top - Px(kStatsH), rightR, statusRect_.top };
    const int newsH = (state_.news && fetcher_.NewsEnabled()) ? Px(kNewsH) : 0;
    newsRect_   = { rightX, statsRect_.top - newsH, rightR, statsRect_.top };
    chartRect_  = { rightX, btnY + btnH + m, rightR, newsRect_.top - m };
    assert(chartRect_.bottom >= chartRect_.top);
}

// ---------------------------------------------------------------------------
// Theme

void App::ApplyTheme() {
    const bool dark = (cfg_.theme == ThemeMode::Dark) ||
                      (cfg_.theme == ThemeMode::System && SystemPrefersDark());
    theme_ = &ThemeFor(dark);
    if (hBgBrush_ != nullptr)   { DeleteObject(hBgBrush_); }
    if (hListBrush_ != nullptr) { DeleteObject(hListBrush_); }
    hBgBrush_   = CreateSolidBrush(theme_->bgRef);
    hListBrush_ = CreateSolidBrush(theme_->listBgRef);

    const BOOL useDark = dark ? TRUE : FALSE;
    const HRESULT hr = DwmSetWindowAttribute(hwnd_, kDwmUseImmersiveDarkMode, &useDark, sizeof(useDark));
    (void)hr;  // pre-20H1 builds ignore the attribute; the client area is still themed

    const wchar_t* sub = dark ? L"DarkMode_Explorer" : L"Explorer";
    const HWND controls[] = { hList_, hTabs_, hRefreshBtn_, hWeeklyBtn_, hAddBtn_, hRemoveBtn_, hReloadBtn_ };
    for (HWND h : controls) {
        if (h != nullptr) { SetWindowTheme(h, sub, nullptr); }
    }
    for (HWND h : hRangeBtns_) {
        if (h != nullptr) { SetWindowTheme(h, sub, nullptr); }
    }
    for (HWND h : hToolBtns_) {
        if (h != nullptr) { SetWindowTheme(h, sub, nullptr); }
    }
    chartDirty_ = true;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    if (weekly_) { weekly_->SetTheme(*theme_); }
}

void App::SetThemeMode(ThemeMode mode) {
    cfg_.theme = mode;
    const wchar_t* text = (mode == ThemeMode::Light) ? L"light" : (mode == ThemeMode::Dark) ? L"dark" : L"system";
    std::wstring err;
    if (!WriteSetting(cfg_.path, L"theme", text, err)) { SetStatus(err); }
    ApplyTheme();
    SyncViewMenu();
}

void App::SyncViewMenu() {
    assert(hMenu_ != nullptr);
    auto check = [this](int id, bool on) {
        CheckMenuItem(hMenu_, static_cast<UINT>(id), MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
    };
    EnableMenuItem(hMenu_, IDM_DATA_LOCAL, MF_BYCOMMAND |
                   ((dataFolder_.empty() && startupNote_.empty()) ? MF_GRAYED : MF_ENABLED));
    check(IDM_CANDLES,   state_.candles);
    check(IDM_COMPARE,   state_.compare);
    check(IDM_SMA20,     state_.sma20);
    check(IDM_SMA50,     state_.sma50);
    check(IDM_BOLLINGER, state_.bollinger);
    check(IDM_RSI,       state_.rsi);
    check(IDM_INSET,     state_.inset);
    check(IDM_NEWS,      state_.news);
    check(IDM_BENCHMARK, state_.benchmark);
    check(IDM_PORTFOLIO, state_.portfolio);
    check(IDM_WEEKBREAKS, state_.weekBreaks);
    EnableMenuItem(hMenu_, IDM_BENCHMARK, MF_BYCOMMAND | (cfg_.benchmark.empty() ? MF_GRAYED : MF_ENABLED));
    check(IDM_MINTRAY,   cfg_.minimizeToTray);
    EnableMenuItem(hMenu_, IDM_NEWS, MF_BYCOMMAND | (fetcher_.NewsEnabled() || hwnd_ == nullptr ? MF_ENABLED : MF_GRAYED));
    const int themeId = (cfg_.theme == ThemeMode::Light) ? IDM_THEME_LIGHT
                      : (cfg_.theme == ThemeMode::Dark)  ? IDM_THEME_DARK : IDM_THEME_SYSTEM;
    CheckMenuRadioItem(hMenu_, IDM_THEME_SYSTEM, IDM_THEME_DARK, static_cast<UINT>(themeId), MF_BYCOMMAND);
    const bool flags[kTools.size()] = {
        state_.candles, state_.compare, state_.sma20, state_.sma50,
        state_.bollinger, state_.rsi, state_.inset, state_.news, state_.benchmark, state_.portfolio,
    };
    for (size_t i = 0; i < kTools.size(); ++i) {
        if (hToolBtns_[i] != nullptr) {
            SendMessageW(hToolBtns_[i], BM_SETCHECK, flags[i] ? BST_CHECKED : BST_UNCHECKED, 0);
            const bool off = (kTools[i].id == IDM_NEWS && !fetcher_.NewsEnabled() && hwnd_ != nullptr) ||
                             (kTools[i].id == IDM_BENCHMARK && cfg_.benchmark.empty());
            EnableWindow(hToolBtns_[i], off ? FALSE : TRUE);
        }
    }
    const bool weeklyOpen = weekly_ && weekly_->IsOpen();
    check(IDM_WEEKLY, weeklyOpen);
    if (hWeeklyBtn_ != nullptr) { SendMessageW(hWeeklyBtn_, BM_SETCHECK, weeklyOpen ? BST_CHECKED : BST_UNCHECKED, 0); }
    DrawMenuBar(hwnd_);
}

void App::ToggleOption(bool& flag) {
    flag = !flag;
    SyncViewMenu();
    RedrawChart();
}

// ---------------------------------------------------------------------------
// Data requests

void App::RequestAllSummaries() {
    lastRefresh_ = UnixNow();   // the off-hours cadence counts from here
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        if (!fetcher_.Enqueue(JobKind::Summary, i, 0)) { SetStatus(L"Fetch queue is full"); }
    }
}

void App::RequestQuotes() {
    const bool queued = fetcher_.EnqueueQuote();
    (void)queued;  // disabled by config, or already pending
}

void App::RequestChart(bool clearCurrent) {
    if (!HasStocks()) { return; }
    assert(selected_ < cfg_.stockCount);
    assert(range_ < kRanges.size());
    if (clearCurrent) {
        chartValid_[selected_] = false;
        RedrawChart();
    }
    if (!fetcher_.Enqueue(JobKind::Chart, selected_, range_)) { SetStatus(L"Fetch queue is full"); }
    if (state_.compare) {
        for (size_t i = 0; i < cfg_.stockCount; ++i) {
            if (i != selected_) { fetcher_.Enqueue(JobKind::Chart, i, range_); }
        }
    }
}

void App::RequestInset(bool clearCurrent) {
    if (!state_.inset || !HasStocks()) { return; }
    if (clearCurrent) {
        insetValid_[selected_] = false;
        RedrawChart();
    }
    if (!fetcher_.Enqueue(JobKind::Inset, selected_, cfg_.insetRange)) { SetStatus(L"Fetch queue is full"); }
}

void App::RequestNews(bool clearCurrent) {
    if (!state_.news || !fetcher_.NewsEnabled() || !HasStocks()) { return; }
    if (clearCurrent) {
        (*news_)[selected_] = NewsCache{};
        InvalidateRect(hwnd_, &newsRect_, FALSE);
    }
    fetcher_.Enqueue(JobKind::News, selected_, 0);
}

void App::RequestBench() {
    if (!(state_.benchmark || state_.portfolio) || cfg_.benchmark.empty()) { return; }
    fetcher_.EnqueueBench(range_);
}

// Warms the caches for every other ticker so switching is instant. Runs
// after the selected ticker's own data has arrived, so it never delays it.
void App::PrefetchOthers() {
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        if (i == selected_) { continue; }
        if (!chartValid_[i]) { fetcher_.Enqueue(JobKind::Chart, i, range_); }
        if (state_.inset && !insetValid_[i]) { fetcher_.Enqueue(JobKind::Inset, i, cfg_.insetRange); }
    }
}

// Queues FX pairs for every holding whose currency differs from the
// portfolio currency and has no rate yet.
void App::EnsureFxRates() {
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        if (PositionOf(i).qty <= 0.0) { continue; }
        const std::wstring cur = CurrencyOf(i);
        if (cur.empty() || SameSymbol(cur, cfg_.portfolioCurrency)) { continue; }
        if (std::isnan(RateToPortfolio(cur))) { fetcher_.EnqueueFx(cur, cfg_.portfolioCurrency); }
    }
}

void App::SelectStock(size_t index) {
    if (index >= cfg_.stockCount) { return; }
    selected_ = index;
    const size_t row = rows_.rowOf[index];
    if (static_cast<size_t>(SendMessageW(hList_, LB_GETCURSEL, 0, 0)) != row) {
        SendMessageW(hList_, LB_SETCURSEL, static_cast<WPARAM>(row), 0);
    }
    // Cached data shows immediately; a silent refresh is queued behind it.
    RequestChart(!chartValid_[index]);
    RequestInset(!insetValid_[index]);
    RequestNews(!(*news_)[index].valid);
    if (weekly_) { weekly_->SetSymbol(cfg_.stocks[index].symbol, cfg_.stocks[index].name); }
    RedrawAll();
}

void App::SelectRange(size_t index) {
    if (index >= kRanges.size()) { return; }
    range_ = index;
    // Every button, not just the new one: auto-radio buttons clear their group
    // only when clicked, so Ctrl+1..8 used to leave the old range pressed too.
    for (size_t i = 0; i < kRanges.size(); ++i) {
        SendMessageW(hRangeBtns_[i], BM_SETCHECK, i == index ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    for (size_t i = 0; i < kMaxStocks; ++i) { chartValid_[i] = false; }
    benchValid_ = false;
    RequestChart(true);
    RequestBench();
}

void App::RedrawChart() {
    chartDirty_ = true;
    InvalidateRect(hwnd_, &chartRect_, FALSE);
}

void App::RedrawAll() {
    chartDirty_ = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::InvalidateListItem(size_t index) {
    assert(index < kMaxStocks);
    RECT rc{};
    const WPARAM row = static_cast<WPARAM>(rows_.rowOf[index]);
    if (SendMessageW(hList_, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rc)) != LB_ERR) {
        InvalidateRect(hList_, &rc, FALSE);   // the item paints its own background
    }
}

void App::SetStatus(const std::wstring& text) {
    status_ = text;
    InvalidateRect(hwnd_, &statusRect_, FALSE);
}

// ---------------------------------------------------------------------------
// Derived figures

App::PriceChange App::ComputeChange(const QuoteData& q) const {
    PriceChange pc;
    if (!q.valid) { return pc; }
    const Series& s = q.series;
    const QuoteMeta& m = q.meta;
    if (s.count == 0 && m.price <= 0.0) { return pc; }

    pc.last = (m.price > 0.0) ? m.price : s.pts[s.count - 1].close;
    if (s.count >= 1) {
        // If the newest bar is today's (partial) bar, the previous close is
        // the bar before it; otherwise the newest bar *is* the previous close.
        const bool lastIsToday = (m.marketTime > 0) &&
            LocalDay(s.pts[s.count - 1].time, m.gmtOffsetSec) == LocalDay(m.marketTime, m.gmtOffsetSec);
        if (lastIsToday) { pc.prev = (s.count >= 2) ? s.pts[s.count - 2].close : m.chartPrevClose; }
        else             { pc.prev = s.pts[s.count - 1].close; }
    } else {
        pc.prev = m.chartPrevClose;
    }
    if (pc.prev <= 0.0 || pc.last <= 0.0) { return pc; }
    pc.change = pc.last - pc.prev;
    pc.pct    = pc.change / pc.prev * 100.0;
    pc.valid  = true;
    return pc;
}

std::wstring App::CurrencyOf(size_t index) const {
    assert(index < cfg_.stockCount);
    const StockEntry& e = cfg_.stocks[index];
    if (!e.currency.empty()) { return e.currency; }
    return (*summaries_)[index].meta.currency;
}

double App::RateToPortfolio(const std::wstring& cur) const {
    if (cur.empty() || SameSymbol(cur, cfg_.portfolioCurrency)) { return 1.0; }
    for (const FxRate& r : fx_) {
        if (r.valid && SameSymbol(r.from, cur) && SameSymbol(r.to, cfg_.portfolioCurrency)) { return r.rate; }
    }
    return kNaN;
}

// Dividends per share over the last 365 days, from the (5Y/1Y) inset data.
double App::TrailingDividends(size_t index) const {
    assert(index < cfg_.stockCount);
    if (!insetValid_[index]) { return kNaN; }
    const QuoteData& q = (*insets_)[index];
    if (!q.valid) { return kNaN; }
    const int64_t since = UnixNow() - 365 * 86400;
    double total = 0.0;
    for (size_t k = 0; k < q.dividendCount && k < kMaxDividends; ++k) {
        if (q.dividends[k].time >= since) { total += q.dividends[k].amount; }
    }
    return total;
}

Position App::PositionOf(size_t index) const {
    assert(index < cfg_.stockCount);
    const StockEntry& e = cfg_.stocks[index];
    if (e.txCount > 0) { return ComputePosition(e.tx.data(), e.txCount); }
    Position p;
    p.qty      = e.holding.qty;
    p.acb      = e.holding.cost;
    p.cost     = e.holding.qty * e.holding.cost;
    p.invested = p.cost;
    return p;
}

double App::DividendsReceivedFor(size_t index) const {
    assert(index < cfg_.stockCount);
    const StockEntry& e = cfg_.stocks[index];
    if (e.txCount == 0 || !insetValid_[index] || !(*insets_)[index].valid) { return kNaN; }
    const QuoteData& q = (*insets_)[index];
    return DividendsReceived(e.tx.data(), e.txCount, q.dividends.data(), q.dividendCount);
}

int App::PortfolioHeightFor(const Portfolio& p) const {
    if (!p.any) { return 0; }
    return Px(kPortfolioBase) + Px(kPortfolioLine) * static_cast<int>(PortfolioExtraLines(p));
}

// Prices, dividends and FX arrive after the first layout, and each can add
// or remove a line, so the panel is resized whenever its height no longer
// matches what the painter is about to draw.
void App::RelayoutIfPortfolioResized() {
    const int want = PortfolioHeightFor(ComputePortfolio());
    if (portfolioRect_.bottom - portfolioRect_.top != want) { Layout(); }
    InvalidateRect(hwnd_, &portfolioRect_, FALSE);
}

size_t App::PortfolioExtraLines(const Portfolio& p) {
    size_t n = 0;
    if (p.income > 0.0) { ++n; }
    if (p.realised != 0.0 || p.received > 0.0) { ++n; }
    if (p.cash != 0.0) { ++n; }
    return n;
}

App::Portfolio App::ComputePortfolio() const {
    Portfolio p;
    p.cash = cfg_.cash;                       // counted in the total, never in the gain
    p.any  = p.cash != 0.0;
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        const Position pos = PositionOf(i);
        const bool hasTx = cfg_.stocks[i].txCount > 0;
        if (pos.qty <= 0.0 && !(hasTx && pos.realised != 0.0)) { continue; }
        p.any = true;
        const QuoteData& q = (*summaries_)[i];
        const PriceChange pc = ComputeChange(q);
        if (!pc.valid) {
            if (pos.qty > 0.0) { p.incomplete = true; }
            continue;
        }
        const double rate = RateToPortfolio(CurrencyOf(i));
        if (std::isnan(rate)) {
            p.partial = true;
            continue;
        }
        p.value    += pos.qty * pc.last * rate;
        p.cost     += pos.cost * rate;
        p.day      += pos.qty * pc.change * rate;
        p.realised += pos.realised * rate;
        const double div = TrailingDividends(i);
        if (!std::isnan(div)) { p.income += pos.qty * div * rate; }
        const double rec = DividendsReceivedFor(i);
        if (!std::isnan(rec)) { p.received += rec * rate; }
    }
    return p;
}

void App::CheckAlerts(size_t stock, const PriceChange& pc) {
    assert(stock < cfg_.stockCount);
    if (!pc.valid) { return; }
    const StockEntry& e = cfg_.stocks[stock];
    AlertState& st = alerts_[stock];
    if (e.alert.above > 0.0) {
        const bool hit = pc.last >= e.alert.above;
        if (hit && !st.aboveActive) {
            TrayBalloon(e.symbol + L" alert", e.symbol + L" is at " + FormatPrice(pc.last) +
                                              L", above " + FormatPrice(e.alert.above));
            SetStatus(e.symbol + L" rose above " + FormatPrice(e.alert.above));
        }
        st.aboveActive = hit;
    } else {
        st.aboveActive = false;
    }
    if (e.alert.below > 0.0) {
        const bool hit = pc.last <= e.alert.below;
        if (hit && !st.belowActive) {
            TrayBalloon(e.symbol + L" alert", e.symbol + L" is at " + FormatPrice(pc.last) +
                                              L", below " + FormatPrice(e.alert.below));
            SetStatus(e.symbol + L" fell below " + FormatPrice(e.alert.below));
        }
        st.belowActive = hit;
    } else {
        st.belowActive = false;
    }
}

// ---------------------------------------------------------------------------
// Tray

void App::UpdateTrayTip() {
    if (!trayAdded_) { return; }
    std::wstring tip = kWindowTitle;
    for (size_t row = 0; row < rows_.count; ++row) {   // screen order: the tip is short, Monitor gets in first
        const size_t i = rows_.stockAt[row];
        const PriceChange pc = ComputeChange((*summaries_)[i]);
        if (!pc.valid) { continue; }
        const std::wstring line = L"\n" + cfg_.stocks[i].symbol + L"  " + FormatPrice(pc.last) + L"  " + FormatPct(pc.pct);
        if (tip.size() + line.size() >= 127) { break; }  // szTip is 128 wchar_t
        tip += line;
    }
    wcscpy_s(tray_.szTip, tip.c_str());
    tray_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &tray_);
}

void App::TrayBalloon(const std::wstring& title, const std::wstring& text) {
    if (!trayAdded_) { return; }
    NOTIFYICONDATAW n = tray_;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(n.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(n.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void App::ShowFromTray() {
    ShowWindow(hwnd_, SW_SHOW);
    if (IsIconic(hwnd_)) { ShowWindow(hwnd_, SW_RESTORE); }
    SetForegroundWindow(hwnd_);
}

void App::OnTray(LPARAM lp, WPARAM wp) {
    const UINT event = LOWORD(lp);
    if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_LBUTTONUP || event == NIN_BALLOONUSERCLICK) {
        ShowFromTray();
        return;
    }
    if (event != WM_CONTEXTMENU && event != WM_RBUTTONUP) { return; }
    HMENU menu = CreatePopupMenu();
    assert(menu != nullptr);
    AppendMenuW(menu, MF_STRING, IDM_TRAY_SHOW, L"&Show StockTool");
    AppendMenuW(menu, MF_STRING, IDM_REFRESH, L"&Refresh now");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"E&xit");
    SetForegroundWindow(hwnd_);  // required for the menu to dismiss properly
    const int x = GET_X_LPARAM(wp);
    const int y = GET_Y_LPARAM(wp);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, x, y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

// ---------------------------------------------------------------------------
// Ticker commands

void App::OnAddTicker() {
    if (cfg_.stockCount >= kMaxStocks) {
        SetStatus(L"Limit of " + std::to_wstring(kMaxStocks) + L" tickers reached");
        return;
    }
    // The dialog stays open until closed; each Add calls back into AddTicker.
    const size_t added = RunAddTickerDialog(hInst_, hwnd_, cfg_, fetcher_,
        [this](const StockEntry& entry, std::wstring& err) { return AddTicker(entry, err); });
    if (added > 1) { SetStatus(L"Added " + std::to_wstring(added) + L" tickers"); }
}

bool App::AddTicker(const StockEntry& entry, std::wstring& err) {
    assert(!entry.symbol.empty());
    if (cfg_.stockCount >= kMaxStocks) {
        err = L"Limit of " + std::to_wstring(kMaxStocks) + L" tickers reached";
        return false;
    }
    if (!WriteStockEntry(cfg_, entry, err)) { return false; }
    const size_t index = cfg_.stockCount;
    cfg_.stocks[index] = entry;
    // New tickers join Watching, unless another list already monitors the symbol.
    cfg_.stocks[index].monitored = ReadMonitored(cfg_.path, entry.symbol);
    ++cfg_.stockCount;
    (*summaries_)[index] = QuoteData{};
    chartValid_[index]   = false;
    insetValid_[index]   = false;
    (*news_)[index]      = NewsCache{};
    alerts_[index]       = AlertState{};
    RebuildList();

    fetcher_.UpdateConfig(cfg_);   // drops pending jobs, so re-request everything
    RequestAllSummaries();
    RequestQuotes();
    SelectStock(index);
    SetStatus(L"Added " + entry.symbol);
    assert(cfg_.stockCount <= kMaxStocks);
    return true;
}

void App::OnEditTicker() {
    if (!HasStocks()) { return; }
    const size_t index = selected_;
    StockEntry edited = cfg_.stocks[index];
    if (!RunEditTickerDialog(hInst_, hwnd_, cfg_, fetcher_, index, edited)) { return; }
    std::wstring err;
    if (!ApplyTickerEdit(index, edited, err)) { SetStatus(err); }
}

// Renames/relabels cfg_.stocks[index] in the file and in memory. Holding and
// alert settings follow the ticker; list order is preserved.
bool App::ApplyTickerEdit(size_t index, const StockEntry& edited, std::wstring& err) {
    assert(index < cfg_.stockCount);
    assert(!edited.symbol.empty());
    const StockEntry old = cfg_.stocks[index];
    const bool symbolChanged = !SameSymbol(old.symbol, edited.symbol);
    const bool changed = symbolChanged || old.name != edited.name || old.currency != edited.currency;
    if (!changed) { return true; }

    StockEntry& e = cfg_.stocks[index];
    e.symbol   = edited.symbol;
    e.name     = edited.name;
    e.currency = edited.currency;
    bool ok = true;
    if (symbolChanged) {
        // Old keys go, then the section is rewritten in order with the new
        // symbol, then holding/alert/currency are re-keyed.
        ok = DeleteStockEntry(cfg_, old.symbol, err) &&
             WriteStockOrder(cfg_, err) &&
             WriteHolding(cfg_.path, e.symbol, e.holding, err) &&
             WriteAlert(cfg_.path, e.symbol, e.alert, err) &&
             WriteCurrency(cfg_.path, e.symbol, e.currency, err) &&
             WriteMonitored(cfg_.path, e.symbol, e.monitored, err);
    } else {
        // Name/currency only: WriteStockEntry never clears a currency
        // override, so write it explicitly (an empty code deletes the key).
        ok = WriteStockEntry(cfg_, e, err) && WriteCurrency(cfg_.path, e.symbol, e.currency, err);
    }
    if (!ok) {
        cfg_.stocks[index] = old;   // keep memory and file consistent
        return false;
    }

    if (symbolChanged) {
        (*summaries_)[index] = QuoteData{};
        chartValid_[index]   = false;
        insetValid_[index]   = false;
        (*news_)[index]      = NewsCache{};
        alerts_[index]       = AlertState{};
    }
    RebuildList();
    fetcher_.UpdateConfig(cfg_);
    RequestAllSummaries();
    RequestQuotes();
    EnsureFxRates();
    SelectStock(index);
    Layout();
    RedrawAll();
    SetStatus(symbolChanged ? old.symbol + L" is now " + e.symbol : L"Updated " + e.symbol);
    return true;
}

void App::OnRemoveTicker() {
    if (!HasStocks()) { return; }
    assert(selected_ < cfg_.stockCount);
    if (cfg_.stockCount <= 1 && cfg_.listName.empty()) {
        SetStatus(L"Keep at least one ticker in the default list");
        return;
    }
    const std::wstring symbol = cfg_.stocks[selected_].symbol;
    std::wstring err;
    if (!DeleteStockEntry(cfg_, symbol, err)) {
        SetStatus(err);
        return;
    }
    DropStockAt(selected_);
    SetStatus(L"Removed " + symbol);
}

// The file no longer lists cfg_.stocks[index]: drop it and its caches, then
// select whatever now sits where its row was.
void App::DropStockAt(size_t index) {
    assert(index < cfg_.stockCount);
    const size_t row = rows_.rowOf[index];
    // Shift the tail down by one (bounded by kMaxStocks).
    for (size_t i = index; i + 1 < cfg_.stockCount && i + 1 < kMaxStocks; ++i) {
        cfg_.stocks[i]     = cfg_.stocks[i + 1];
        (*summaries_)[i]   = (*summaries_)[i + 1];
        (*charts_)[i]      = (*charts_)[i + 1];
        chartValid_[i]     = chartValid_[i + 1];
        (*insets_)[i]      = (*insets_)[i + 1];
        insetValid_[i]     = insetValid_[i + 1];
        (*news_)[i]        = (*news_)[i + 1];
        alerts_[i]         = alerts_[i + 1];
    }
    --cfg_.stockCount;
    cfg_.stocks[cfg_.stockCount]   = StockEntry{};
    (*summaries_)[cfg_.stockCount] = QuoteData{};
    chartValid_[cfg_.stockCount]   = false;
    insetValid_[cfg_.stockCount]   = false;
    (*news_)[cfg_.stockCount]      = NewsCache{};
    selected_ = 0;
    RebuildList();

    fetcher_.UpdateConfig(cfg_);
    RequestAllSummaries();
    RequestQuotes();
    // Select whatever now sits where the removed row was on screen.
    if (HasStocks()) { SelectStock(rows_.stockAt[min(row, cfg_.stockCount - 1)]); }
    Layout();
    RedrawAll();
}

void App::MoveTickerToList(size_t stock, size_t listIndex) {
    if (!HasStocks() || stock >= cfg_.stockCount || listIndex >= cfg_.listCount) { return; }
    const std::wstring to = cfg_.lists[listIndex];
    if (SameSymbol(to, cfg_.listName)) { return; }
    if (cfg_.stockCount <= 1 && cfg_.listName.empty()) {
        SetStatus(L"Keep at least one ticker in the default list");
        return;
    }
    const std::wstring symbol = cfg_.stocks[stock].symbol;
    const std::wstring label  = to.empty() ? std::wstring(L"Watch list") : to;
    std::wstring err;
    const MoveResult result = MoveStockToList(cfg_, symbol, to, err);
    if (result == MoveResult::Failed) {
        SetStatus(err);
        return;
    }
    DropStockAt(stock);
    SetStatus(result == MoveResult::AlreadyThere
                  ? symbol + L" was already in " + label + L"; removed it from this list"
                  : L"Moved " + symbol + L" to " + label);
}

void App::OnMoveTicker(int delta) {
    assert(delta == 1 || delta == -1);
    if (!HasStocks()) { return; }
    const size_t i = selected_;
    // Within its own group: tickers of the other group between the two keep their places.
    const size_t j = NeighbourInGroup(cfg_, i, delta);
    if (j >= cfg_.stockCount) { return; }
    std::swap(cfg_.stocks[i], cfg_.stocks[j]);
    std::wstring err;
    if (!WriteStockOrder(cfg_, err)) {
        std::swap(cfg_.stocks[i], cfg_.stocks[j]);
        SetStatus(err);
        return;
    }
    std::swap((*summaries_)[i], (*summaries_)[j]);
    std::swap((*charts_)[i], (*charts_)[j]);
    std::swap(chartValid_[i], chartValid_[j]);
    std::swap((*insets_)[i], (*insets_)[j]);
    std::swap(insetValid_[i], insetValid_[j]);
    std::swap((*news_)[i], (*news_)[j]);
    std::swap(alerts_[i], alerts_[j]);
    selected_ = j;
    RebuildList();
    fetcher_.UpdateConfig(cfg_);
    RequestAllSummaries();
    SelectStock(j);
}

// Moves the selected ticker between Monitor and Watching. Only the row order
// changes, so nothing is fetched again.
void App::OnToggleMonitor() {
    if (!HasStocks()) { return; }
    assert(selected_ < cfg_.stockCount);
    StockEntry& e = cfg_.stocks[selected_];
    const bool next = !e.monitored;
    std::wstring err;
    if (!WriteMonitored(cfg_.path, e.symbol, next, err)) {
        SetStatus(err);
        return;
    }
    e.monitored = next;
    RebuildList();
    InvalidateRect(hList_, nullptr, FALSE);
    SetStatus(e.symbol + (next ? L" moved to Monitor" : L" moved to Watching"));
}

void App::OnEditHolding() {
    if (!HasStocks()) { return; }
    StockEntry& e = cfg_.stocks[selected_];
    Holding h = e.holding;
    if (!RunHoldingDialog(hInst_, hwnd_, e.symbol, h)) { return; }
    std::wstring err;
    if (!WriteHolding(cfg_.path, e.symbol, h, err)) {
        SetStatus(err);
        return;
    }
    e.holding = h;
    fetcher_.UpdateConfig(cfg_);
    EnsureFxRates();
    Layout();
    RedrawAll();
    SetStatus((h.qty > 0.0) ? L"Holding saved for " + e.symbol : L"Holding cleared for " + e.symbol);
}

void App::OnEditAlerts() {
    if (!HasStocks()) { return; }
    StockEntry& e = cfg_.stocks[selected_];
    Alert a = e.alert;
    if (!RunAlertsDialog(hInst_, hwnd_, e.symbol, a)) { return; }
    std::wstring err;
    if (!WriteAlert(cfg_.path, e.symbol, a, err)) {
        SetStatus(err);
        return;
    }
    e.alert = a;
    alerts_[selected_] = AlertState{};
    fetcher_.UpdateConfig(cfg_);
    CheckAlerts(selected_, ComputeChange((*summaries_)[selected_]));
    InvalidateListItem(selected_);
    SetStatus(L"Alerts saved for " + e.symbol);
}

// Swaps in a freshly loaded config: every per-ticker cache starts over.
void App::ApplyConfig(const Config& fresh) {
    const std::wstring current = HasStocks() ? cfg_.stocks[selected_].symbol : L"";
    size_t newSel = 0;
    for (size_t i = 0; i < fresh.stockCount; ++i) {
        if (SameSymbol(fresh.stocks[i].symbol, current)) { newSel = i; }
    }
    cfg_ = fresh;
    for (size_t i = 0; i < kMaxStocks; ++i) {
        (*summaries_)[i] = QuoteData{};
        chartValid_[i]   = false;
        insetValid_[i]   = false;
        (*news_)[i]      = NewsCache{};
        alerts_[i]       = AlertState{};
    }
    quoteCount_ = 0;
    selected_   = newSel;
    RebuildList();
    RebuildTabs();
    RebuildListMenu();
    KillTimer(hwnd_, kRefreshTimer);
    SetTimer(hwnd_, kRefreshTimer, cfg_.refreshSeconds * 1000u, nullptr);

    fetcher_.UpdateConfig(cfg_);
    LoadPortfolioHistory();
    ApplyTheme();
    SyncViewMenu();
    Layout();
    RequestAllSummaries();
    RequestQuotes();
    if (HasStocks()) { SelectStock(newSel); }
    else             { RedrawAll(); }
}

// Re-reads stocktool.cfg (tickers, refresh interval, URL templates) without
// restarting. Keeps the current selection if its symbol is still listed.
void App::OnReloadConfig() {
    Config fresh;
    std::wstring err;
    if (!LoadConfig(cfg_.path, cfg_.listName, fresh, err)) {
        SetStatus(L"Reload failed: " + err);   // keep running on the old config
        return;
    }
    ApplyConfig(fresh);
    RememberConfigStamp();
    SetStatus(L"Reloaded " + std::to_wstring(cfg_.stockCount) + L" tickers from " + cfg_.path);
}

// ---------------------------------------------------------------------------
// Data folder

// This PC's own file always holds [state] and [location]; the watch lists come
// from the data folder named there when it can be reached, else from this file.
bool App::OpenConfig(std::wstring& err) {
    localPath_ = DefaultConfigPath();
    assert(!localPath_.empty());
    if (GetFileAttributesW(localPath_.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (!WriteDefaultConfig(localPath_, err)) { return false; }
    }
    LoadViewState(localPath_, state_);
    std::wstring path = localPath_;
    const std::wstring folder = ReadDataFolder(localPath_);
    if (!folder.empty()) {
        const std::wstring shared = ConfigPathIn(folder);
        constexpr int kMaxTries = 20;
        for (int tries = 0; tries < kMaxTries; ++tries) {
            if (GetFileAttributesW(shared.c_str()) != INVALID_FILE_ATTRIBUTES) {
                path        = shared;
                dataFolder_ = folder;
                break;
            }
            const std::wstring text = L"StockTool's data folder has no config just now:\n\n" + shared +
                L"\n\nIs the drive there, and Dropbox running?\n\nRetry to look again, or Cancel to use this "
                L"PC's own config for this session:\n" + localPath_;
            if (MessageBoxW(nullptr, text.c_str(), L"StockTool", MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY) { break; }
        }
        if (dataFolder_.empty()) {
            startupNote_ = L"Data folder " + folder + L" not found: using this PC's own config for now";
        }
    }
    assert(dataFolder_.empty() == (path == localPath_));
    return LoadConfig(path, state_.list, cfg_, err);
}

bool App::PickFolder(std::wstring& folder) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        SetStatus(L"Cannot open the folder picker");
        return false;
    }
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        const HRESULT set = dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        (void)set;
    }
    const HRESULT titled = dlg->SetTitle(L"Data folder for StockTool's config (a Dropbox folder, say)");
    (void)titled;
    bool ok = false;
    if (SUCCEEDED(dlg->Show(hwnd_))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                folder = path;
                ok = !folder.empty();
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return ok;
}

// File > Data folder...: copies the config shown now into the chosen folder,
// or takes up the one already there (another PC put it there).
void App::OnChooseDataFolder() {
    std::wstring folder;
    if (!PickFolder(folder)) { return; }
    const std::wstring target = ConfigPathIn(folder);
    if (_wcsicmp(target.c_str(), cfg_.path.c_str()) == 0) {
        SetStatus(L"Already using " + target);
        return;
    }
    std::wstring text;
    const bool there = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (there) {
        text = L"There is a StockTool config in\n" + folder + L"\nalready.\n\nUse it on this PC from now on? Its watch "
               L"lists, holdings and settings replace the ones shown now, which stay in\n" + cfg_.path;
    } else {
        text = L"Copy the config shown now (watch lists, holdings, transactions, settings and portfolio history) to\n" +
               folder + L"\nand use it from there from now on?\n\nOther PCs can then choose the same folder.";
    }
    if (MessageBoxW(hwnd_, text.c_str(), L"Data folder", MB_YESNO | MB_ICONQUESTION) != IDYES) { return; }
    std::wstring err;
    if (!there && !CopyConfigToFolder(cfg_.path, folder, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"Data folder", MB_ICONERROR | MB_OK);
        return;
    }
    SwitchConfigFile(target, folder);
}

void App::OnUseLocalConfig() {
    const std::wstring text = L"Stop using the data folder on this PC?\n\nStockTool goes back to this PC's own config,\n" +
        localPath_ + L"\nwith the watch lists it had when the data folder was chosen. The data folder's config is "
        L"left as it is.";
    if (MessageBoxW(hwnd_, text.c_str(), L"Data folder", MB_YESNO | MB_ICONQUESTION) != IDYES) { return; }
    SwitchConfigFile(localPath_, L"");
}

// Starts using the config at `path` ("" folder = this PC's own file).
void App::SwitchConfigFile(const std::wstring& path, const std::wstring& folder) {
    assert(!path.empty());
    Config fresh;
    std::wstring err;
    if (!LoadConfig(path, cfg_.listName, fresh, err)) {
        MessageBoxW(hwnd_, (L"Cannot use " + path + L":\n\n" + err).c_str(), L"Data folder", MB_ICONERROR | MB_OK);
        return;
    }
    if (!WriteDataFolder(localPath_, folder, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"Data folder", MB_ICONERROR | MB_OK);
        return;
    }
    dataFolder_ = folder;
    startupNote_.clear();
    ApplyConfig(fresh);
    KillTimer(hwnd_, kWatchTimer);
    if (!dataFolder_.empty()) { SetTimer(hwnd_, kWatchTimer, kWatchMs, nullptr); }
    RememberConfigStamp();
    SyncViewMenu();
    SetStatus((dataFolder_.empty() ? L"Using this PC's own config: " : L"Using the data folder's config: ") + cfg_.path);
}

void App::RememberConfigStamp() {
    cfgStamp_  = FileStamp(cfg_.path);
    cfgWrites_ = ConfigWriteCount();
}

// The data folder's file changed: another PC (through Dropbox) or a hand
// edit. A change that lands in the same few seconds as one of our own writes
// is taken for ours and picked up by the next change or Reload cfg.
void App::OnWatchConfig() {
    if (dataFolder_.empty()) { return; }
    if (!IsWindowEnabled(hwnd_) || GetCapture() != nullptr) { return; }   // a dialog or a drag is under way: later
    const uint64_t stamp = FileStamp(cfg_.path);
    if (stamp == 0 || stamp == cfgStamp_) { return; }   // unchanged, or being replaced just now
    if (ConfigWriteCount() != cfgWrites_) {
        RememberConfigStamp();
        return;
    }
    Config fresh;
    std::wstring err;
    if (!LoadConfig(cfg_.path, cfg_.listName, fresh, err)) {
        SetStatus(L"The data folder's config changed but does not load: " + err);   // tried again next time
        return;
    }
    ApplyConfig(fresh);
    RememberConfigStamp();
    SetStatus(L"The data folder's config changed (another PC?): reloaded " + std::to_wstring(cfg_.stockCount) +
              L" tickers");
}

// ---------------------------------------------------------------------------
// Watch lists

void App::SwitchList(const std::wstring& name) {
    if (SameSymbol(name, cfg_.listName)) { return; }
    Config fresh;
    std::wstring err;
    if (!LoadConfig(cfg_.path, name, fresh, err)) {
        SetStatus(L"Cannot open list: " + err);
        return;
    }
    ApplyConfig(fresh);
    SaveState();
    SetStatus(L"Watch list: " + (cfg_.listName.empty() ? L"Watch list" : cfg_.listName));
}

void App::OnNewList() {
    if (cfg_.listCount >= kMaxLists) {
        SetStatus(L"Limit of " + std::to_wstring(kMaxLists) + L" watch lists reached");
        return;
    }
    std::wstring name;
    if (!RunListNameDialog(hInst_, hwnd_, L"Name for the new watch list:", name)) { return; }
    for (size_t i = 0; i < cfg_.listCount; ++i) {
        if (SameSymbol(cfg_.lists[i], name)) {
            SetStatus(L"A list called " + name + L" already exists");
            return;
        }
    }
    std::wstring err;
    if (!CreateList(cfg_.path, name, err)) {
        SetStatus(err);
        return;
    }
    SwitchList(name);
}

void App::OnRenameList() {
    if (cfg_.listName.empty()) {
        SetStatus(L"The default watch list cannot be renamed");
        return;
    }
    std::wstring name = cfg_.listName;
    if (!RunListNameDialog(hInst_, hwnd_, L"New name for " + cfg_.listName + L":", name)) { return; }
    if (SameSymbol(name, cfg_.listName)) { return; }
    for (size_t i = 0; i < cfg_.listCount; ++i) {
        if (SameSymbol(cfg_.lists[i], name)) {
            SetStatus(L"A list called " + name + L" already exists");
            return;
        }
    }
    std::wstring err;
    if (!RenameList(cfg_.path, cfg_.listName, name, err)) {
        SetStatus(err);
        return;
    }
    Config fresh;
    if (!LoadConfig(cfg_.path, name, fresh, err)) {
        SetStatus(err);
        return;
    }
    ApplyConfig(fresh);
    SaveState();
    SetStatus(L"Renamed list to " + name);
}

void App::OnDeleteList() {
    if (cfg_.listName.empty()) {
        SetStatus(L"The default watch list cannot be deleted");
        return;
    }
    const std::wstring text = L"Delete the watch list \"" + cfg_.listName + L"\" and its " +
                              std::to_wstring(cfg_.stockCount) + L" ticker(s)?";
    if (MessageBoxW(hwnd_, text.c_str(), L"Delete list", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) { return; }
    std::wstring err;
    const std::wstring gone = cfg_.listName;
    if (!DeleteList(cfg_.path, gone, err)) {
        SetStatus(err);
        return;
    }
    Config fresh;
    if (!LoadConfig(cfg_.path, L"", fresh, err)) {
        SetStatus(err);
        return;
    }
    ApplyConfig(fresh);
    SaveState();
    SetStatus(L"Deleted list " + gone);
}

// ---------------------------------------------------------------------------
// CSV export

bool App::SaveCsvDialog(const wchar_t* suggested, std::wstring& path) {
    std::array<wchar_t, MAX_PATH> file{};
    wcscpy_s(file.data(), file.size(), suggested);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = hwnd_;
    ofn.lpstrFilter = L"CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0";
    ofn.lpstrFile   = file.data();
    ofn.nMaxFile    = static_cast<DWORD>(file.size());
    ofn.lpstrDefExt = L"csv";
    ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) { return false; }
    path = file.data();
    return !path.empty();
}

bool App::OpenCsvDialog(std::wstring& path) {
    std::array<wchar_t, MAX_PATH> file{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = hwnd_;
    ofn.lpstrFilter = L"CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0";
    ofn.lpstrFile   = file.data();
    ofn.nMaxFile    = static_cast<DWORD>(file.size());
    ofn.lpstrTitle  = L"Import a WebBroker Holdings or Activity export";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) { return false; }
    path = file.data();
    return !path.empty();
}

bool App::ReadWholeFile(const std::wstring& path, std::string& bytes, std::wstring& err) {
    constexpr DWORD kMaxBytes = 8u * 1024u * 1024u;   // an export is a few hundred KB at most
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"Cannot open " + path;
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart > kMaxBytes) {
        CloseHandle(h);
        err = L"File is too large to be a broker export: " + path;
        return false;
    }
    bytes.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    const BOOL ok = bytes.empty() || ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(h);
    if (!ok || got != bytes.size()) {
        err = L"Cannot read " + path;
        return false;
    }
    return true;
}

bool App::WriteTextFile(const std::wstring& path, const std::string& utf8, std::wstring& err) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"Cannot create " + path;
        return false;
    }
    static const char kBom[] = "\xEF\xBB\xBF";   // so Excel reads UTF-8
    DWORD written = 0;
    const BOOL ok = WriteFile(h, kBom, 3, &written, nullptr) &&
                    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);
    if (!ok) {
        err = L"Cannot write " + path;
        return false;
    }
    return true;
}

void App::OnExportList() {
    std::wstring path;
    if (!SaveCsvDialog(L"watchlist.csv", path)) { return; }
    std::string csv = "Symbol,Name,Currency,Last,Change,Change%,PrevClose,Shares,AvgCost,Value,52wHigh,52wLow,Group\r\n";
    for (size_t row = 0; row < rows_.count; ++row) {   // screen order
        const size_t i = rows_.stockAt[row];
        const StockEntry& e  = cfg_.stocks[i];
        const QuoteData&  q  = (*summaries_)[i];
        const PriceChange pc = ComputeChange(q);
        csv += CsvField(e.symbol) + "," + CsvField(e.name) + "," + CsvField(CurrencyOf(i)) + ",";
        if (pc.valid) {
            csv += CsvNum(pc.last, 2) + "," + CsvNum(pc.change, 2) + "," + CsvNum(pc.pct, 2) + "," + CsvNum(pc.prev, 2);
        } else {
            csv += ",,,";
        }
        const Position pos = PositionOf(i);
        csv += "," + (pos.qty > 0.0 ? CsvNum(pos.qty, 4) : "") +
               "," + (pos.acb > 0.0 ? CsvNum(pos.acb, 4) : "") +
               "," + (pos.qty > 0.0 && pc.valid ? CsvNum(pos.qty * pc.last, 2) : "") +
               "," + (q.valid && q.meta.wk52High > 0.0 ? CsvNum(q.meta.wk52High, 2) : "") +
               "," + (q.valid && q.meta.wk52Low > 0.0 ? CsvNum(q.meta.wk52Low, 2) : "") +
               "," + (e.monitored ? "Monitor" : "Watching") + "\r\n";
    }
    std::wstring err;
    if (!WriteTextFile(path, csv, err)) { SetStatus(err); return; }
    SetStatus(L"Exported " + std::to_wstring(cfg_.stockCount) + L" rows to " + path);
}

void App::OnExportChart() {
    if (!HasStocks() || !chartValid_[selected_] || !(*charts_)[selected_].valid) {
        SetStatus(L"No chart data to export yet");
        return;
    }
    const QuoteData& q = (*charts_)[selected_];
    const std::wstring suggested = cfg_.stocks[selected_].symbol + L"-" + kRanges[range_].label + L".csv";
    std::wstring path;
    if (!SaveCsvDialog(suggested.c_str(), path)) { return; }
    const DateStyle ds = kRanges[range_].intraday ? DateStyle::FullTime : DateStyle::Full;
    std::string csv = "Date,Open,High,Low,Close,Volume,Dividend\r\n";
    for (size_t i = 0; i < q.series.count; ++i) {
        const Candle& c = q.series.pts[i];
        double div = 0.0;
        for (size_t k = 0; k < q.dividendCount; ++k) {
            const int64_t next = (i + 1 < q.series.count) ? q.series.pts[i + 1].time : INT64_MAX;
            if (q.dividends[k].time >= c.time && q.dividends[k].time < next) { div += q.dividends[k].amount; }
        }
        csv += CsvField(FormatDate(c.time, q.meta.gmtOffsetSec, ds)) + "," + CsvNum(c.open, 4) + "," +
               CsvNum(c.high, 4) + "," + CsvNum(c.low, 4) + "," + CsvNum(c.close, 4) + "," +
               CsvNum(c.volume, 0) + "," + (div > 0.0 ? CsvNum(div, 4) : "") + "\r\n";
    }
    std::wstring err;
    if (!WriteTextFile(path, csv, err)) { SetStatus(err); return; }
    SetStatus(L"Exported " + std::to_wstring(q.series.count) + L" bars to " + path);
}

// File > Import from TD: a WebBroker Holdings or Activity CSV becomes
// [holdings] or [transactions] lines, after a summary the user confirms.
void App::OnImportBroker() {
    std::wstring path;
    if (!OpenCsvDialog(path)) { return; }
    std::string bytes;
    std::wstring err;
    if (!ReadWholeFile(path, bytes, err)) { SetStatus(err); return; }
    auto result = std::make_unique<ImportResult>();
    if (!ParseBrokerCsv(DecodeTextFile(bytes), *result, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"Import from TD", MB_OK | MB_ICONWARNING);
        return;
    }
    auto plan = std::make_unique<ImportPlan>();
    BuildImportPlan(*result, cfg_.path, *plan);
    if (plan->count == 0) {
        MessageBoxW(hwnd_, L"No buys, sells or positions were found in that file.", L"Import from TD", MB_OK | MB_ICONINFORMATION);
        return;
    }
    bool addUnknown = false;
    const std::wstring title = L"From " + path;
    if (!RunImportDialog(hInst_, hwnd_, title, DescribeImportPlan(*plan), addUnknown)) { return; }
    size_t written = 0;
    if (!ApplyImportPlan(*plan, cfg_, addUnknown, written, err)) {
        SetStatus(L"Import failed: " + err);
        OnReloadConfig();          // pick up whatever was written before the failure
        return;
    }
    OnReloadConfig();
    SetStatus(L"Imported " + std::to_wstring(written) + L" symbol" + (written == 1 ? L"" : L"s") +
              (plan->holdings ? L" (holdings)" : L" (transactions)") + L" from " + path);
}

// ---------------------------------------------------------------------------
// Message handlers

void App::OnSize(WPARAM wp) {
    if (wp == SIZE_MINIMIZED) {
        if (cfg_.minimizeToTray) { ShowWindow(hwnd_, SW_HIDE); }
        return;
    }
    Layout();
    RedrawAll();
}

LRESULT App::OnNotify(const NMHDR* hdr) {
    assert(hdr != nullptr);
    if (hdr->code == TTN_GETDISPINFOW) {
        auto* info = reinterpret_cast<NMTTDISPINFOW*>(const_cast<NMHDR*>(hdr));
        tipText_ = AreaTipText(hdr->idFrom);
        info->lpszText = tipText_.empty() ? nullptr : tipText_.data();
        return 0;
    }
    if (hdr->hwndFrom == hTabs_ && hdr->code == TCN_SELCHANGE) {
        const int sel = TabCtrl_GetCurSel(hTabs_);
        if (sel >= 0 && static_cast<size_t>(sel) < cfg_.listCount) { SwitchList(cfg_.lists[static_cast<size_t>(sel)]); }
        return 0;
    }
    return 0;
}

void App::OnCommand(int id, UINT code) {
    if (id == IDC_LIST && code == LBN_SELCHANGE) {
        const LRESULT sel = SendMessageW(hList_, LB_GETCURSEL, 0, 0);
        if (sel != LB_ERR && static_cast<size_t>(sel) < rows_.count) { SelectStock(rows_.stockAt[static_cast<size_t>(sel)]); }
        return;
    }
    if (id == IDC_LIST && code == LBN_DBLCLK) {
        OnEditTicker();
        return;
    }
    if (id >= IDC_RANGE_BASE && id < IDC_RANGE_BASE + static_cast<int>(kRanges.size()) && code == BN_CLICKED) {
        SelectRange(static_cast<size_t>(id - IDC_RANGE_BASE));
        return;
    }
    if (id >= IDM_RANGE_BASE && id < IDM_RANGE_BASE + static_cast<int>(kRanges.size())) {
        SelectRange(static_cast<size_t>(id - IDM_RANGE_BASE));
        return;
    }
    if (id >= IDM_LIST_BASE && id < IDM_LIST_BASE + static_cast<int>(kMaxLists)) {
        const size_t i = static_cast<size_t>(id - IDM_LIST_BASE);
        if (i < cfg_.listCount) { SwitchList(cfg_.lists[i]); }
        return;
    }
    if (id >= IDM_MOVETO_BASE && id < IDM_MOVETO_BASE + static_cast<int>(kMaxLists)) {
        MoveTickerToList(selected_, static_cast<size_t>(id - IDM_MOVETO_BASE));
        return;
    }
    switch (id) {
    case IDM_CANDLES:   ToggleOption(state_.candles); break;
    case IDM_COMPARE:   ToggleOption(state_.compare); RequestChart(false); break;
    case IDM_SMA20:     ToggleOption(state_.sma20); break;
    case IDM_SMA50:     ToggleOption(state_.sma50); break;
    case IDM_BOLLINGER: ToggleOption(state_.bollinger); break;
    case IDM_RSI:       ToggleOption(state_.rsi); break;
    case IDM_INSET:     ToggleOption(state_.inset); RequestInset(false); break;
    case IDM_WEEKBREAKS: ToggleOption(state_.weekBreaks); break;
    case IDM_NEWS:      ToggleOption(state_.news); Layout(); RequestNews(false); RedrawAll(); break;
    case IDM_BENCHMARK: ToggleOption(state_.benchmark); RequestBench(); break;
    case IDM_PORTFOLIO: ToggleOption(state_.portfolio); RequestBench(); break;
    case IDM_TRANSACTIONS: OnEditTransactions(); break;
    case IDM_HEALTH:    OnShowHealth(); break;
    case IDM_WEEKLY:    OnShowWeekly(); break;
    case IDM_THEME_SYSTEM: SetThemeMode(ThemeMode::System); break;
    case IDM_THEME_LIGHT:  SetThemeMode(ThemeMode::Light); break;
    case IDM_THEME_DARK:   SetThemeMode(ThemeMode::Dark); break;
    case IDM_MINTRAY: {
        cfg_.minimizeToTray = !cfg_.minimizeToTray;
        std::wstring err;
        if (!WriteSetting(cfg_.path, L"minimize_to_tray", cfg_.minimizeToTray ? L"1" : L"0", err)) { SetStatus(err); }
        SyncViewMenu();
        break;
    }
    case IDC_REFRESH:
    case IDM_REFRESH:   Refresh(); break;
    case IDC_RELOAD:
    case IDM_RELOAD:    OnReloadConfig(); break;
    case IDM_DATA_FOLDER: OnChooseDataFolder(); break;
    case IDM_DATA_LOCAL:  OnUseLocalConfig(); break;
    case IDM_EXPORT_LIST:  OnExportList(); break;
    case IDM_EXPORT_CHART: OnExportChart(); break;
    case IDM_IMPORT_BROKER: OnImportBroker(); break;
    case IDC_ADD:
    case IDM_ADD:       OnAddTicker(); break;
    case IDM_EDIT:      OnEditTicker(); break;
    case IDC_REMOVE:
    case IDM_REMOVE:    OnRemoveTicker(); break;
    case IDM_MOVEUP:    OnMoveTicker(-1); break;
    case IDM_MOVEDOWN:  OnMoveTicker(+1); break;
    case IDM_MONITOR:   OnToggleMonitor(); break;
    case IDM_HOLDING:   OnEditHolding(); break;
    case IDM_ALERTS:    OnEditAlerts(); break;
    case IDM_LIST_NEW:    OnNewList(); break;
    case IDM_LIST_RENAME: OnRenameList(); break;
    case IDM_LIST_DELETE: OnDeleteList(); break;
    case IDM_TRAY_SHOW: ShowFromTray(); break;
    case IDM_TRAY_EXIT:
    case IDM_EXIT:      PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
    case IDM_HELP:      ShowHelpWindow(hInst_, hwnd_, theme_->dark); break;
    case IDM_CHECKUPDATE: CheckForUpdates(); break;
    case IDM_ABOUT: {
        const std::wstring text = std::wstring(L"StockTool ") + kVersionText +
            L"\n\nWin32 C++ stock watch list and charts.\nData: Yahoo Finance (unofficial endpoints).\n\n"
            L"Config: " + cfg_.path +
            (dataFolder_.empty() ? L"" : L"\n(data folder; window state stays in " + localPath_ + L")");
        MessageBoxW(hwnd_, text.c_str(), L"About StockTool", MB_ICONINFORMATION | MB_OK);
        break;
    }
    default: break;
    }
}

void App::OnContextMenu(HWND source, int x, int y) {
    if (source != hList_) { return; }
    if (x == -1 && y == -1) {  // keyboard: anchor at the list
        x = listRect_.left + Px(20);
        y = listRect_.top + Px(20);
        ClientToScreen(hwnd_, reinterpret_cast<POINT*>(&x));
    } else {
        POINT p{ x, y };
        ScreenToClient(hList_, &p);
        const LRESULT hit = SendMessageW(hList_, LB_ITEMFROMPOINT, 0, MAKELPARAM(p.x, p.y));
        const size_t row = static_cast<size_t>(LOWORD(hit));
        if (HIWORD(hit) == 0 && row < rows_.count) { SelectStock(rows_.stockAt[row]); }
    }
    HMENU ticker = GetSubMenu(hMenu_, 2);
    assert(ticker != nullptr);
    TrackPopupMenu(ticker, TPM_RIGHTBUTTON, x, y, 0, hwnd_, nullptr);
}

// The list box is subclassed only to let a ticker row be dragged onto a list
// tab; everything else goes to the list box as before.
LRESULT CALLBACK App::ListSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    App* self = reinterpret_cast<App*>(ref);
    assert(self != nullptr);
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ListSubclassProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (self != nullptr && self->OnListMouse(msg, wp, lp)) { return 0; }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// Press arms a drag; moving past the system drag distance with more than one
// list starts it. The list box first gets a button-up at the press point, so
// it finishes an ordinary click on that row and lets go of the mouse; from
// then on the mouse is ours until the drop, Esc, or a capture change.
bool App::OnListMouse(UINT msg, WPARAM wp, LPARAM lp) {
    const int x = GET_X_LPARAM(lp);
    const int y = GET_Y_LPARAM(lp);
    switch (msg) {
    case WM_LBUTTONDOWN:
        listPressed_ = HasStocks();
        listPress_   = POINT{ x, y };
        return false;
    case WM_MOUSEMOVE: {
        if (listDragging_) {
            const int tab = TabAtListPoint(x, y);
            SetDropTab(tab);
            SetCursor(LoadCursorW(nullptr, tab >= 0 ? IDC_HAND : IDC_NO));
            return true;
        }
        if (!listPressed_ || (wp & MK_LBUTTON) == 0) { return false; }
        const bool moved = std::abs(x - listPress_.x) > GetSystemMetrics(SM_CXDRAG) ||
                         std::abs(y - listPress_.y) > GetSystemMetrics(SM_CYDRAG);
        if (!moved || cfg_.listCount < 2) { return false; }
        listPressed_ = false;
        DefSubclassProc(hList_, WM_LBUTTONUP, 0, MAKELPARAM(listPress_.x, listPress_.y));
        if (!HasStocks()) { return true; }
        listDragStock_ = selected_;
        listDragging_  = true;
        SetCapture(hList_);
        SetStatus(L"Drop " + cfg_.stocks[listDragStock_].symbol + L" on a list tab to move it there (Esc cancels)");
        return true;
    }
    case WM_LBUTTONUP:
        listPressed_ = false;
        if (!listDragging_) { return false; }
        EndListDrag(true, x, y);
        return true;
    case WM_KEYDOWN:
        if (listDragging_ && wp == VK_ESCAPE) {
            EndListDrag(false, 0, 0);
            return true;
        }
        return false;
    case WM_CAPTURECHANGED:
        if (listDragging_) { EndListDrag(false, 0, 0); }
        return false;
    default:
        return false;
    }
}

// Index into cfg_.lists of the tab under (x, y) in list-client px, or -1 when
// that is no tab or the active list's own.
int App::TabAtListPoint(int x, int y) const {
    if (hTabs_ == nullptr || !IsWindowVisible(hTabs_)) { return -1; }
    POINT p{ x, y };
    MapWindowPoints(hList_, hTabs_, &p, 1);
    TCHITTESTINFO hit{};
    hit.pt = p;
    const int tab = TabCtrl_HitTest(hTabs_, &hit);
    if (tab < 0 || static_cast<size_t>(tab) >= cfg_.listCount) { return -1; }
    if (SameSymbol(cfg_.lists[static_cast<size_t>(tab)], cfg_.listName)) { return -1; }
    return tab;
}

void App::SetDropTab(int tab) {
    if (tab == dropTab_) { return; }
    if (dropTab_ >= 0) { TabCtrl_HighlightItem(hTabs_, dropTab_, FALSE); }
    if (tab >= 0) { TabCtrl_HighlightItem(hTabs_, tab, TRUE); }
    dropTab_ = tab;
}

void App::EndListDrag(bool drop, int x, int y) {
    assert(listDragging_);
    const int tab = drop ? TabAtListPoint(x, y) : -1;
    listDragging_ = false;    // first: ReleaseCapture re-enters through WM_CAPTURECHANGED
    SetDropTab(-1);
    if (GetCapture() == hList_) { ReleaseCapture(); }
    if (tab >= 0) {
        MoveTickerToList(listDragStock_, static_cast<size_t>(tab));
    } else {
        SetStatus(drop ? L"Not moved: drop on another list's tab" : L"Move cancelled");
    }
}

// Off-hours the prices cannot change, so the timer only refreshes every
// closedRefreshSeconds (still often enough to notice the next session's
// times) and exactly when a known session opens. F5 always refreshes.
void App::OnTimer() {
    int64_t nextOpen = INT64_MAX;
    if (MarketsClosed(nextOpen)) {
        const int64_t now = UnixNow();
        const bool due = now >= nextOpen || now - lastRefresh_ >= static_cast<int64_t>(cfg_.closedRefreshSeconds);
        if (!due) {
            InvalidateRect(hwnd_, &statusRect_, FALSE);   // countdown in the status line
            return;
        }
    }
    Refresh();
}

bool App::MarketsClosed(int64_t& nextOpen) const {
    const int64_t now = UnixNow();
    nextOpen = INT64_MAX;
    bool known = false;
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        const QuoteMeta& m = (*summaries_)[i].meta;
        if (!(*summaries_)[i].valid || m.regularStart <= 0) { continue; }
        known = true;
        if (MarketOpen(m, now)) { return false; }
        if (m.regularStart > now && m.regularStart < nextOpen) { nextOpen = m.regularStart; }
    }
    return known;
}

void App::Refresh() {
    RequestAllSummaries();
    RequestQuotes();
    RequestChart(false);
    RequestInset(false);
    RequestNews(false);
    RequestBench();
    for (size_t i = 0; i < kMaxFx; ++i) {
        if (fx_[i].valid) { fetcher_.EnqueueFx(fx_[i].from, fx_[i].to); }
    }
}

void App::OnMouseMove(int x, int y, bool buttonDown) {
    if (dragging_) {
        if (!buttonDown) {          // released outside the window: treat as a drop
            OnLButtonUp(x, y);
            return;
        }
        const float px = static_cast<float>(x) - dragDX_;
        const float py = static_cast<float>(y) - dragDY_;
        float fx = state_.insetX;
        float fy = state_.insetY;
        ChartInsetFractionFor(ToRectF(chartRect_), BuildChartInput(), scale_, px, py, fx, fy);
        if (fx != state_.insetX || fy != state_.insetY) {
            state_.insetX = fx;
            state_.insetY = fy;
            RedrawChart();
        }
        return;
    }
    if (!tracking_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize    = sizeof(tme);
        tme.dwFlags   = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        tracking_ = (TrackMouseEvent(&tme) != FALSE);
    }
    // The chart is drawn in client coordinates, so hover is client coordinates too.
    const POINT p{ x, y };
    const bool inChart = PtInRect(&chartRect_, p) != FALSE;
    const int nx = inChart ? x : -1;
    const int ny = inChart ? y : -1;
    if (nx != hoverX_ || ny != hoverY_) {
        hoverX_ = nx;
        hoverY_ = ny;
        InvalidateRect(hwnd_, &chartRect_, FALSE);
    }
}

void App::OnMouseLeave() {
    tracking_ = false;
    if (hoverX_ != -1) {
        hoverX_ = -1;
        hoverY_ = -1;
        InvalidateRect(hwnd_, &chartRect_, FALSE);
    }
}

// Headline row under the mouse, or -1.
int App::NewsRowAt(int x, int y) const {
    const POINT p{ x, y };
    if (!state_.news || !HasStocks() || !PtInRect(&newsRect_, p)) { return -1; }
    const NewsCache& nc = (*news_)[selected_];
    const int rowH = Px(kNewsRowH);
    const int top  = newsRect_.top + Px(22);
    if (y < top) { return -1; }
    const int row = (y - top) / rowH;
    if (row < 0 || static_cast<size_t>(row) >= nc.count) { return -1; }
    return row;
}

void App::OnLButtonDown(int x, int y) {
    const int row = NewsRowAt(x, y);
    if (row >= 0) {
        const NewsItem& item = (*news_)[selected_].items[static_cast<size_t>(row)];
        if (!item.link.empty()) {
            // Opens the headline in the default browser (a user-initiated navigation).
            ShellExecuteW(hwnd_, L"open", item.link.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    RectF box;
    if (!InsetHit(x, y, box)) { return; }
    dragging_ = true;
    dragDX_   = static_cast<float>(x) - box.X;
    dragDY_   = static_cast<float>(y) - box.Y;
    // Capture keeps moves coming while the cursor is outside the window; it
    // is best effort (refused for a background window) - the drag itself
    // follows the button state in the mouse messages, not the capture.
    SetCapture(hwnd_);
    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
}

void App::OnLButtonUp(int x, int y) {
    (void)x;
    (void)y;
    if (!dragging_) { return; }
    dragging_ = false;
    if (GetCapture() == hwnd_) { ReleaseCapture(); }
    SaveState();   // remember the new spot right away
    RedrawChart();
}

bool App::OnSetCursor() {
    POINT p{};
    if (!GetCursorPos(&p) || !ScreenToClient(hwnd_, &p)) { return false; }
    if (NewsRowAt(p.x, p.y) >= 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return true;
    }
    RectF box;
    if (!dragging_ && !InsetHit(p.x, p.y, box)) { return false; }
    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
    return true;
}

void App::OnDpiChanged(WPARAM wp, LPARAM lp) {
    scale_ = static_cast<float>(HIWORD(wp)) / 96.0f;
    assert(scale_ > 0.0f);
    CreateFonts();
    const RECT* r = reinterpret_cast<const RECT*>(lp);
    assert(r != nullptr);
    SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
    RedrawAll();
}

void App::OnSettingChange(LPARAM lp) {
    const wchar_t* what = reinterpret_cast<const wchar_t*>(lp);
    if (what != nullptr && cfg_.theme == ThemeMode::System && wcscmp(what, L"ImmersiveColorSet") == 0) {
        ApplyTheme();
    }
}

void App::OnMeasureItem(MEASUREITEMSTRUCT* mis) {
    assert(mis != nullptr);
    if (mis->CtlID == static_cast<UINT>(IDC_LIST)) { mis->itemHeight = static_cast<UINT>(ListRowHeight(mis->itemID)); }
}

void App::OnDrawItem(const DRAWITEMSTRUCT* dis) {
    assert(dis != nullptr);
    if (dis->CtlID != static_cast<UINT>(IDC_LIST) || dis->itemID == static_cast<UINT>(-1)) { return; }
    const size_t row = dis->itemID;
    if (row >= rows_.count) { return; }
    Graphics g(dis->hDC);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    RECT body = dis->rcItem;
    if (rows_.HeaderAbove(row)) {
        // Taken from the bottom up, so a row clamped at extreme scaling keeps its ticker whole.
        body.top = max(body.top, body.bottom - Px(kListItemH));
        const RECT heading{ dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, body.top };
        PaintGroupHeader(g, heading, rows_.IsMonitorRow(row) ? L"Monitor" : L"Watching");
    }
    PaintListItem(g, body, rows_.stockAt[row], (dis->itemState & ODS_SELECTED) != 0);
}

void App::OnSummaryReady(size_t stock) {
    if (stock >= cfg_.stockCount) { return; }
    QuoteData& q = (*summaries_)[stock];
    if (!fetcher_.CopySummary(stock, q)) { return; }
    if (!SameSymbol(q.symbol, cfg_.stocks[stock].symbol)) {
        q = QuoteData{};  // result for a symbol that has since moved or gone
        return;
    }
    if (!q.valid)               { SetStatus(cfg_.stocks[stock].symbol + L": " + q.error); }
    else if (!q.source.empty()) { SetStatus(cfg_.stocks[stock].symbol + L": daily data via " + q.source + L" (" + q.error + L")"); }
    else                        { SetStatus(L"Updated " + TimeNow()); }
    CheckAlerts(stock, ComputeChange(q));
    UpdateTrayTip();
    InvalidateListItem(stock);
    if (PositionOf(stock).qty > 0.0) { EnsureFxRates(); }
    if (ComputePortfolio().any) {
        RelayoutIfPortfolioResized();
        MaybeRecordHistory();
    }
    if (stock == selected_) {
        InvalidateRect(hwnd_, &headerRect_, FALSE);
        InvalidateRect(hwnd_, &statsRect_, FALSE);
    }
}

void App::OnChartReady(size_t stock, size_t range) {
    if (stock >= cfg_.stockCount || range != range_) { return; }  // stale
    QuoteData& fresh = *incoming_;
    if (!fetcher_.CopyChart(stock, range, fresh)) { return; }
    if (!SameSymbol(fresh.symbol, cfg_.stocks[stock].symbol)) { return; }  // list changed meanwhile
    QuoteData& q = (*charts_)[stock];
    const bool changed = !chartValid_[stock] || !SameBars(q, fresh);
    if (changed) { q = fresh; }
    chartValid_[stock] = true;
    if (stock == selected_ && !q.valid) { SetStatus(cfg_.stocks[stock].symbol + L": " + q.error); }
    if (changed && (stock == selected_ || state_.compare)) { RedrawChart(); }
    if (stock == selected_) { PrefetchOthers(); }
}

void App::OnInsetReady(size_t stock, size_t range) {
    if (stock >= cfg_.stockCount || range != cfg_.insetRange) { return; }
    QuoteData& fresh = *incoming_;
    if (!fetcher_.CopyInset(stock, range, fresh)) { return; }
    if (!SameSymbol(fresh.symbol, cfg_.stocks[stock].symbol)) { return; }
    QuoteData& q = (*insets_)[stock];
    const bool changed = !insetValid_[stock] || !SameBars(q, fresh);
    if (changed) { q = fresh; }
    insetValid_[stock] = true;
    if (stock == selected_) {
        if (changed) {
            RedrawChart();
            InvalidateRect(hwnd_, &headerRect_, FALSE);   // dividend income line
        }
        PrefetchOthers();
    }
    if (PositionOf(stock).qty > 0.0 || cfg_.stocks[stock].txCount > 0) { RelayoutIfPortfolioResized(); }
}

void App::OnQuoteReady() {
    std::wstring err;
    if (!fetcher_.CopyQuotes(*quotes_, quoteCount_, err)) { return; }
    if (!err.empty()) { SetStatus(L"Fundamentals: " + err); }
    InvalidateRect(hwnd_, &statsRect_, FALSE);
}

void App::OnFxReady() {
    if (!fetcher_.CopyFx(fx_)) { return; }
    if (ComputePortfolio().any) {
        RelayoutIfPortfolioResized();
        MaybeRecordHistory();
    }
    InvalidateRect(hwnd_, &headerRect_, FALSE);
}

void App::OnNewsReady(size_t stock) {
    if (stock >= cfg_.stockCount) { return; }
    NewsCache& nc = (*news_)[stock];
    std::wstring symbol;
    if (!fetcher_.CopyNews(stock, nc.items, nc.count, symbol, nc.error)) { return; }
    if (!SameSymbol(symbol, cfg_.stocks[stock].symbol)) {
        nc = NewsCache{};
        return;
    }
    nc.valid = true;
    if (stock == selected_) { InvalidateRect(hwnd_, &newsRect_, FALSE); }
}

void App::OnBenchReady(size_t range) {
    if (range != range_) { return; }
    QuoteData& fresh = *incoming_;
    if (!fetcher_.CopyBench(range, fresh)) { return; }
    if (!SameSymbol(fresh.symbol, cfg_.benchmark)) { return; }
    const bool changed = !benchValid_ || !SameBars(*bench_, fresh);
    if (changed) { *bench_ = fresh; }
    benchValid_ = true;
    if (changed && state_.benchmark) { RedrawChart(); }
}

void App::OnBackoff(size_t seconds) {
    SetStatus(L"The data provider is rate limiting us (HTTP 429); pausing fetches for " +
              std::to_wstring(seconds / 60) + L" min");
}

void App::OnEditTransactions() {
    if (!HasStocks()) { return; }
    StockEntry& e = cfg_.stocks[selected_];
    std::array<Transaction, kMaxTxPerSymbol> tx = e.tx;
    size_t count = e.txCount;
    if (!RunTransactionsDialog(hInst_, hwnd_, e.symbol, tx, count)) { return; }
    std::wstring err;
    if (!WriteTransactions(cfg_.path, e.symbol, tx.data(), count, err)) {
        SetStatus(err);
        return;
    }
    e.tx      = tx;
    e.txCount = count;
    fetcher_.UpdateConfig(cfg_);
    EnsureFxRates();
    if (count > 0 && !insetValid_[selected_]) { RequestInset(false); }   // for dividends received
    Layout();
    RedrawAll();
    SetStatus(std::to_wstring(count) + L" transaction(s) saved for " + e.symbol);
}

// Text for a callback tip: the painted regions (whose figures change and
// whose lines are elided when the panel is narrow) and the Bench button
// (which names the configured index).
std::wstring App::AreaTipText(UINT_PTR id) const {
    // The toolbar entries with no fixed tip text are answered here.
    for (size_t i = 0; i < kTools.size(); ++i) {
        if (kTools[i].tip != nullptr || id != reinterpret_cast<UINT_PTR>(hToolBtns_[i])) { continue; }
        assert(kTools[i].id == IDM_BENCHMARK);
        const std::wstring head = L"Benchmark index\r\n";
        if (cfg_.benchmark.empty()) { return head + L"No index is configured (benchmark= in stocktool.cfg)."; }
        return head + cfg_.benchmark + L", rebased to the start of the range and drawn as a dashed line.\r\n"
                      L"The price above that line means it is beating the market over this window.";
    }
    if (id == kTipHeader) {
        if (!HasStocks()) { return L"This list is empty. Use Add… (Ctrl+N) to put tickers in it."; }
        const StockEntry& e = cfg_.stocks[selected_];
        const QuoteData&  q = (*summaries_)[selected_];
        const PriceChange pc = ComputeChange(q);
        std::wstring s = e.symbol + (e.name.empty() ? L"" : L" \x2013 " + e.name);
        if (!q.valid) { return s + L"\r\n" + (q.error.empty() ? L"Loading…" : q.error); }
        if (pc.valid) {
            s += L"\r\nLast " + FormatPrice(pc.last) + L" " + CurrencyOf(selected_) + L"   " + FormatChange(pc.change, pc.pct);
        }
        if (q.meta.marketTime > 0) {
            s += L"\r\nAs of " + FormatDate(q.meta.marketTime, q.meta.gmtOffsetSec, DateStyle::FullTime);
            if (q.meta.regularStart > 0) { s += MarketOpen(q.meta, UnixNow()) ? L" (market open)" : L" (market closed)"; }
        }
        if (!q.source.empty()) { s += L"\r\nDaily data via " + q.source + L"; the usual provider failed."; }
        const Position pos = PositionOf(selected_);
        if (pos.qty > 0.0 || pos.realised != 0.0) {
            const bool hasTx = e.txCount > 0;
            s += L"\r\n\r\nHolding " + FormatMoney(pos.qty) + L" sh";
            if (pos.acb > 0.0) { s += (hasTx ? L" at an average cost (ACB) of " : L" at ") + FormatPrice(pos.acb); }
            if (pc.valid && pos.qty > 0.0) {
                const double value = pos.qty * pc.last;
                s += L"\r\nValue " + FormatMoney(value) + L"   Day " + FormatSignedMoney(pos.qty * pc.change);
                if (pos.cost > 0.0) {
                    s += L"\r\n" + std::wstring(hasTx ? L"Unrealised " : L"Gain ") + FormatSignedMoney(value - pos.cost) +
                         L" (" + FormatPct((value - pos.cost) / pos.cost * 100.0) + L") on a cost of " + FormatMoney(pos.cost);
                }
            }
            if (pos.realised != 0.0) { s += L"\r\nRealised on sales " + FormatSignedMoney(pos.realised); }
            const double rec = DividendsReceivedFor(selected_);
            if (!std::isnan(rec) && rec > 0.0) { s += L"\r\nDividends received " + FormatMoney(rec); }
            const double div = TrailingDividends(selected_);
            if (!std::isnan(div) && div > 0.0 && pos.qty > 0.0) {
                s += L"\r\nDividend income about " + FormatMoney(pos.qty * div) + L" a year at the current rate";
            }
        } else {
            s += L"\r\n\r\nNo position recorded. Ticker > Transactions… or Holding… adds one.";
        }
        return s;
    }
    if (id == kTipPortfolio) {
        const Portfolio p = ComputePortfolio();
        if (!p.any) { return {}; }
        const std::wstring& cur = cfg_.portfolioCurrency;
        std::wstring s = L"Everything held in " + (cfg_.listName.empty() ? std::wstring(L"this watch list") : cfg_.listName) +
                         L", converted to " + cur + L"\r\n";
        s += L"\r\nValue " + FormatMoney(p.value) + L" " + cur;
        if (p.partial)    { s += L" so far — an exchange rate has not arrived yet"; }
        if (p.incomplete) { s += L" so far — a price has not arrived yet"; }
        if (p.value > 0.0) {
            s += L"\r\nToday " + FormatSignedMoney(p.day) + L" (" + FormatPct(p.day / (p.value - p.day) * 100.0) + L")";
        }
        if (p.cost > 0.0) {
            const double gain = p.value - p.cost;
            s += L"\r\nCost " + FormatMoney(p.cost) + L"\r\nUnrealised " + FormatSignedMoney(gain) +
                 L" (" + FormatPct(gain / p.cost * 100.0) + L")";
        }
        if (p.cash != 0.0) {
            s += L"\r\nCash " + FormatMoney(p.cash) + L"   (total with cash " + FormatMoney(p.value + p.cash) + L")";
        }
        if (p.income > 0.0)   { s += L"\r\nDividend income about " + FormatMoney(p.income) + L" " + cur + L" a year"; }
        if (p.realised != 0.0) { s += L"\r\nRealised on sales " + FormatSignedMoney(p.realised); }
        if (p.received > 0.0)  { s += L"\r\nDividends received " + FormatMoney(p.received); }
        s += L"\r\n\r\nView > Portfolio history charts this over time.";
        return s;
    }
    return {};
}

std::wstring App::HealthText() {
    Fetcher::Health h;
    fetcher_.CopyHealth(h);
    const int64_t now = UnixNow();
    auto ago = [now](int64_t t) -> std::wstring {
        if (t <= 0) { return L"never"; }
        const int64_t d = now - t;
        if (d < 60) { return std::to_wstring(d) + L" s ago"; }
        if (d < 3600) { return std::to_wstring(d / 60) + L" min ago"; }
        return FormatDate(t, 0, DateStyle::FullTime) + L" UTC";
    };
    std::wstring out = L"Endpoint       Status  Latency   Last OK          Fails  Last error\r\n";
    out += L"-------------  ------  --------  ---------------  -----  ----------------------------------------\r\n";
    for (const EndpointHealth& e : h.endpoints) {
        std::array<wchar_t, 512> line{};
        swprintf_s(line.data(), line.size(), L"%-13s  %6s  %6s  %-15s  %5u  %s\r\n",
                   e.name,
                   e.lastStatus > 0 ? std::to_wstring(e.lastStatus).c_str() : L"-",
                   e.lastMs > 0 ? (std::to_wstring(e.lastMs) + L" ms").c_str() : L"-",
                   ago(e.lastOk).c_str(),
                   e.failures,
                   e.lastError.c_str());
        out += line.data();
    }
    out += L"\r\n";
    if (h.backoffUntil > now) {
        out += L"Rate-limit backoff: paused for another " + std::to_wstring(h.backoffUntil - now) + L" s (provider sent HTTP 429)\r\n";
    } else {
        out += L"Rate-limit backoff: none\r\n";
    }
    out += L"Jobs waiting in the fetch queue: " + std::to_wstring(h.pending) + L"\r\n";
    out += L"Config: " + cfg_.path + L"\r\n";
    out += L"\r\nRefreshes every 2 s. Esc closes.\r\n";
    return out;
}

// View > Weekly 3D (menu or toolbar toggle): opens the selected ticker's weeks
// in their own window, which then follows the selection; closes it if open.
void App::OnShowWeekly() {
    if (weekly_ && weekly_->IsOpen()) {
        weekly_->Close();
    } else if (!HasStocks() || !weekly_) {
        SetStatus(L"Add a ticker first");
    } else {
        weekly_->Show(hwnd_, cfg_.stocks[selected_].symbol, cfg_.stocks[selected_].name, *theme_);
    }
    SyncViewMenu();
}

void App::OnShowHealth() {
    ShowHealthWindow(hInst_, hwnd_, theme_->dark, [this]() { return HealthText(); });
}

// ---------------------------------------------------------------------------
// Chart input / inset dragging

ChartInput App::BuildChartInput() {
    ChartInput in;
    const bool has = HasStocks();
    in.data           = (has && chartValid_[selected_]) ? &(*charts_)[selected_] : nullptr;
    in.range          = &kRanges[range_];
    in.opts.candles   = state_.candles;
    in.opts.sma20     = state_.sma20;
    in.opts.sma50     = state_.sma50;
    in.opts.bollinger = state_.bollinger;
    in.opts.rsi       = state_.rsi;
    in.opts.inset     = state_.inset;
    in.opts.weekBreaks = state_.weekBreaks;
    in.inset          = (has && insetValid_[selected_]) ? &(*insets_)[selected_] : nullptr;
    in.insetLabel     = kRanges[cfg_.insetRange].label;
    in.insetX         = state_.insetX;
    in.insetY         = state_.insetY;
    in.opts.benchmark = state_.benchmark && !cfg_.benchmark.empty();
    in.bench          = benchValid_ ? bench_.get() : nullptr;
    in.benchLabel     = cfg_.benchmark.c_str();
    in.compare        = state_.compare;
    for (size_t i = 0; i < cfg_.stockCount; ++i) {
        compareEntries_[i].data   = chartValid_[i] ? &(*charts_)[i] : nullptr;
        compareEntries_[i].symbol = cfg_.stocks[i].symbol.c_str();
    }
    in.entries    = compareEntries_.data();
    in.entryCount = cfg_.stockCount;
    in.hoverX     = dragging_ ? -1 : hoverX_;   // no crosshair while dragging
    in.hoverY     = dragging_ ? -1 : hoverY_;
    in.theme      = theme_;
    return in;
}

PortfolioInput App::BuildPortfolioInput() {
    PortfolioInput in;
    in.history    = history_.get();
    in.range      = range_;
    in.bench      = (benchValid_ && !cfg_.benchmark.empty()) ? bench_.get() : nullptr;
    in.benchLabel = cfg_.benchmark.c_str();
    in.currency   = cfg_.portfolioCurrency.c_str();
    in.hoverX     = hoverX_;
    in.hoverY     = hoverY_;
    in.theme      = theme_;
    return in;
}

void App::LoadPortfolioHistory() {
    assert(history_ != nullptr);
    std::wstring err;
    if (!LoadHistory(HistoryPath(cfg_.path), cfg_.listName, *history_, err)) {
        *history_ = History{};
        SetStatus(err);
    }
    lastHistoryWrite_ = 0;
}

void App::MaybeRecordHistory() {
    assert(history_ != nullptr);
    const Portfolio p = ComputePortfolio();
    if (!p.any || p.partial || p.incomplete || p.value <= 0.0) { return; }
    const int64_t now = UnixNow();
    if (now - lastHistoryWrite_ < 60) { return; }          // a row a minute is plenty
    const int64_t day = LocalCalendarDay(now);
    History& h = *history_;
    const bool sameDay = h.count > 0 && h.pts[h.count - 1].day == day;
    if (sameDay && std::fabs(h.pts[h.count - 1].value - p.value) < 0.005 && std::fabs(h.pts[h.count - 1].cost - p.cost) < 0.005) {
        return;                                             // nothing new to say
    }
    const HistoryPoint pt{ day, p.value, p.cost };
    std::wstring err;
    if (!RecordHistory(HistoryPath(cfg_.path), cfg_.listName, pt, cfg_.portfolioCurrency, err)) {
        SetStatus(err);
        lastHistoryWrite_ = now;                            // do not retry every second
        return;
    }
    lastHistoryWrite_ = now;
    if (sameDay) {
        h.pts[h.count - 1] = pt;
    } else {
        if (h.count == kMaxHistoryPoints) {
            for (size_t i = 1; i < kMaxHistoryPoints; ++i) { h.pts[i - 1] = h.pts[i]; }
            --h.count;
        }
        h.pts[h.count] = pt;
        ++h.count;
    }
    assert(h.count <= kMaxHistoryPoints);
    if (state_.portfolio) { InvalidateRect(hwnd_, &chartRect_, FALSE); }
}

// `box` comes back in client coordinates, like everything the chart draws.
bool App::InsetHit(int x, int y, RectF& box) {
    if (state_.portfolio) { return false; }
    const POINT p{ x, y };
    if (!PtInRect(&chartRect_, p)) { return false; }
    if (!ChartInsetRect(ToRectF(chartRect_), BuildChartInput(), scale_, box)) { return false; }
    return box.Contains(static_cast<float>(x), static_cast<float>(y)) != FALSE;
}

// ---------------------------------------------------------------------------
// Painting

void App::EnsureBackBuffer(HDC hdc, int w, int h) {
    assert(w > 0 && h > 0);
    if (memDC_ != nullptr && bufW_ == w && bufH_ == h) { return; }
    FreeBackBuffer();
    memDC_  = CreateCompatibleDC(hdc);
    memBmp_ = CreateCompatibleBitmap(hdc, w, h);
    assert(memDC_ != nullptr && memBmp_ != nullptr);
    oldBmp_ = SelectObject(memDC_, memBmp_);
    bufW_ = w;
    bufH_ = h;
}

void App::FreeBackBuffer() {
    if (memDC_ != nullptr) {
        SelectObject(memDC_, oldBmp_);
        DeleteDC(memDC_);
        memDC_ = nullptr;
    }
    if (memBmp_ != nullptr) {
        DeleteObject(memBmp_);
        memBmp_ = nullptr;
    }
    bufW_ = 0;
    bufH_ = 0;
}

// Blits the cached chart base (re-rendering it first if anything but the
// mouse changed) and draws the hover overlay on top.
void App::PaintChartLayer(Graphics& g, const ChartInput& in) {
    const int w = chartRect_.right - chartRect_.left;
    const int h = chartRect_.bottom - chartRect_.top;
    if (w <= 0 || h <= 0) { return; }
    if (state_.portfolio) {
        // Few points and no indicators: cheap enough to draw whole on every paint.
        chartDirty_ = true;   // the cached price chart is stale once we come back
        DrawPortfolioChart(g, ToRectF(chartRect_), BuildPortfolioInput(), scale_);
        return;
    }
    if (chartDC_ == nullptr || chartW_ != w || chartH_ != h) {
        if (chartDC_ != nullptr) {
            SelectObject(chartDC_, chartOld_);
            DeleteDC(chartDC_);
            chartDC_ = nullptr;
        }
        if (chartBmp_ != nullptr) { DeleteObject(chartBmp_); }
        chartDC_  = CreateCompatibleDC(memDC_);
        chartBmp_ = CreateCompatibleBitmap(memDC_, w, h);
        assert(chartDC_ != nullptr && chartBmp_ != nullptr);
        chartOld_ = SelectObject(chartDC_, chartBmp_);
        chartW_ = w;
        chartH_ = h;
        chartDirty_ = true;
    }
    if (chartDirty_) {
        Graphics cg(chartDC_);
        cg.SetSmoothingMode(SmoothingModeAntiAlias);
        cg.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        cg.Clear(theme_->bg);
        if (HasStocks()) {
            DrawChartBase(cg, RectF(0.0f, 0.0f, static_cast<REAL>(w), static_cast<REAL>(h)), in, scale_);
        }
        chartDirty_ = false;
    }
    const HDC hdc = g.GetHDC();
    BitBlt(hdc, chartRect_.left, chartRect_.top, w, h, chartDC_, 0, 0, SRCCOPY);
    g.ReleaseHDC(hdc);
    if (HasStocks()) { DrawChartOverlay(g, ToRectF(chartRect_), in, scale_); }
}

void App::OnPaint() {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd_, &ps);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const int w = rc.right;
    const int h = rc.bottom;
    if (w > 0 && h > 0 && hdc != nullptr) {
        EnsureBackBuffer(hdc, w, h);
        {
            Graphics g(memDC_);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
            g.Clear(theme_->bg);
            PaintHeader(g);
            PaintPortfolio(g);
            PaintChartLayer(g, BuildChartInput());
            PaintNews(g);
            PaintStats(g);
            PaintStatus(g);
        }
        BitBlt(hdc, 0, 0, w, h, memDC_, 0, 0, SRCCOPY);
    }
    EndPaint(hwnd_, &ps);
}

void App::PaintHeader(Graphics& g) {
    const Theme& th = *theme_;
    const RectF rc = ToRectF(headerRect_);
    const Font nameFont  = MakeFont(15.0f, scale_, FontStyleBold);
    const Font subFont   = MakeFont(9.5f, scale_);
    const Font priceFont = MakeFont(22.0f, scale_, FontStyleBold);
    const Font chgFont   = MakeFont(10.5f, scale_);
    SolidBrush dark(th.text);
    SolidBrush grey(th.textMuted);
    StringFormat left;
    left.SetFormatFlags(StringFormatFlagsNoWrap);
    left.SetTrimming(StringTrimmingEllipsisCharacter);

    if (!HasStocks()) {
        const std::wstring title = cfg_.listName.empty() ? L"Watch list" : cfg_.listName;
        g.DrawString(title.c_str(), -1, &nameFont, RectF(rc.X, rc.Y, rc.Width, 26.0f * scale_), &left, &dark);
        g.DrawString(L"This list is empty. Use Add… (Ctrl+N) to put tickers in it.", -1, &subFont,
                     RectF(rc.X, rc.Y + 30.0f * scale_, rc.Width, 20.0f * scale_), &left, &grey);
        return;
    }
    assert(selected_ < cfg_.stockCount);
    const StockEntry& entry = cfg_.stocks[selected_];
    const QuoteData&  sum   = (*summaries_)[selected_];

    const std::wstring name = (sum.valid && !sum.meta.longName.empty()) ? sum.meta.longName : entry.name;
    const float nameW = rc.Width * 0.62f;
    g.DrawString(name.c_str(), -1, &nameFont, RectF(rc.X, rc.Y, nameW, 26.0f * scale_), &left, &dark);

    std::wstring sub = entry.symbol;
    if (sum.valid) {
        if (!sum.meta.exchange.empty()) { sub += L"  ·  " + sum.meta.exchange; }
        if (sum.meta.marketTime > 0) {
            sub += L"  ·  As of " + FormatDate(sum.meta.marketTime, sum.meta.gmtOffsetSec, DateStyle::FullTime);
        }
        if (sum.meta.regularStart > 0) {
            sub += MarketOpen(sum.meta, UnixNow()) ? L"  ·  Market open" : L"  ·  Market closed";
        }
    }
    g.DrawString(sub.c_str(), -1, &subFont, RectF(rc.X, rc.Y + 30.0f * scale_, nameW, 20.0f * scale_), &left, &grey);

    const PriceChange pc = ComputeChange(sum);
    if (!pc.valid) { return; }

    // Holding line (third row) when a position exists.
    const Position pos = PositionOf(selected_);
    const bool hasTx = entry.txCount > 0;
    if (pos.qty > 0.0 || (hasTx && pos.realised != 0.0)) {
        const double value = pos.qty * pc.last;
        const double cost  = pos.cost;
        std::wstring line = L"Holding " + FormatMoney(pos.qty) + L" sh";
        if (pos.acb > 0.0) { line += (hasTx ? L" @ ACB " : L" @ ") + FormatPrice(pos.acb); }
        line += L"  ·  Value " + FormatMoney(value);
        if (cost > 0.0) {
            line += (hasTx ? L"  ·  Unrealised " : L"  ·  Gain ") + FormatSignedMoney(value - cost) + L" (" + FormatPct((value - cost) / cost * 100.0) + L")";
        }
        if (hasTx && pos.realised != 0.0) { line += L"  ·  Realised " + FormatSignedMoney(pos.realised); }
        line += L"  ·  Day " + FormatSignedMoney(pos.qty * pc.change);
        const double rec = DividendsReceivedFor(selected_);
        if (hasTx && !std::isnan(rec) && rec > 0.0) { line += L"  ·  Dividends received " + FormatMoney(rec); }
        const double div = TrailingDividends(selected_);
        if (!std::isnan(div) && div > 0.0 && pos.qty > 0.0) { line += L"  ·  Income ~" + FormatMoney(pos.qty * div) + L"/yr"; }
        SolidBrush gainBrush((cost > 0.0 && value < cost) ? th.down : th.up);
        g.DrawString(line.c_str(), -1, &subFont, RectF(rc.X, rc.Y + 50.0f * scale_, rc.Width, 20.0f * scale_), &left, &gainBrush);
    }

    StringFormat right;
    right.SetAlignment(StringAlignmentFar);
    const std::wstring price = FormatPrice(pc.last) + L" " + CurrencyOf(selected_);
    g.DrawString(price.c_str(), -1, &priceFont, RectF(rc.X, rc.Y - 2.0f * scale_, rc.Width, 34.0f * scale_), &right, &dark);
    SolidBrush chgBrush(pc.change >= 0.0 ? th.up : th.down);
    const std::wstring chg = FormatChange(pc.change, pc.pct);
    g.DrawString(chg.c_str(), -1, &chgFont, RectF(rc.X, rc.Y + 32.0f * scale_, rc.Width, 20.0f * scale_), &right, &chgBrush);
}

void App::PaintPortfolio(Graphics& g) {
    const Portfolio p = ComputePortfolio();
    if (!p.any || portfolioRect_.bottom <= portfolioRect_.top) { return; }
    const Theme& th = *theme_;
    const RectF rc = ToRectF(portfolioRect_);
    SolidBrush bg(th.listBg);
    Pen border(th.listDivider, 1.0f);
    g.FillRectangle(&bg, rc);
    g.DrawRectangle(&border, rc);

    const Font labelFont = MakeFont(8.5f, scale_);
    const Font valueFont = MakeFont(12.0f, scale_, FontStyleBold);
    const Font subFont   = MakeFont(8.5f, scale_);
    SolidBrush grey(th.textMuted);
    SolidBrush dark(th.text);
    const float pad = 8.0f * scale_;
    g.DrawString(L"Portfolio", -1, &labelFont, PointF(rc.X + pad, rc.Y + 3.0f * scale_), &grey);
    StringFormat right;
    right.SetAlignment(StringAlignmentFar);
    std::wstring value = FormatMoney(p.value) + L" " + cfg_.portfolioCurrency;
    if (p.partial) { value = L"… " + value; }   // an FX rate is still on its way
    g.DrawString(value.c_str(), -1, &valueFont, RectF(rc.X, rc.Y + 1.0f * scale_, rc.Width - pad, 20.0f * scale_), &right, &dark);

    // Line 2: today's move on the left, gain since cost on the right.
    std::wstring line = L"Day " + FormatSignedMoney(p.day);
    if (p.value > 0.0) { line += L" (" + FormatPct(p.day / (p.value - p.day) * 100.0) + L")"; }
    SolidBrush dayBrush(p.day >= 0.0 ? th.up : th.down);
    StringFormat nowrap;
    nowrap.SetFormatFlags(StringFormatFlagsNoWrap);
    nowrap.SetTrimming(StringTrimmingEllipsisCharacter);
    const RectF line2(rc.X + pad, rc.Y + 24.0f * scale_, rc.Width - 2 * pad, 16.0f * scale_);
    std::wstring total;
    if (p.cost > 0.0) {
        const double gain = p.value - p.cost;
        total = L"Total " + FormatSignedMoney(gain) + L" (" + FormatPct(gain / p.cost * 100.0) + L")";
        // Both on one line: drop the percentages if they would collide.
        auto width = [&](const std::wstring& t) { RectF b; g.MeasureString(t.c_str(), -1, &subFont, PointF(0, 0), &b); return b.Width; };
        const float room = line2.Width - 12.0f * scale_;
        if (width(line) + width(total) > room) { line = L"Day " + FormatSignedMoney(p.day); }
        if (width(line) + width(total) > room) { total = L"Total " + FormatSignedMoney(gain); }
    }
    g.DrawString(line.c_str(), -1, &subFont, line2, &nowrap, &dayBrush);
    if (!total.empty()) {
        const double gain = p.value - p.cost;
        SolidBrush gainBrush(gain >= 0.0 ? th.up : th.down);
        StringFormat rightNoWrap;
        rightNoWrap.SetAlignment(StringAlignmentFar);
        rightNoWrap.SetFormatFlags(StringFormatFlagsNoWrap);
        g.DrawString(total.c_str(), -1, &subFont, line2, &rightNoWrap, &gainBrush);
    }
    // The optional lines pack from the top, so an absent one leaves no gap.
    float nextY = rc.Y + 40.0f * scale_;
    const float lineH = static_cast<float>(kPortfolioLine) * scale_;
    auto drawLine = [&](const std::wstring& text) {
        if (nextY + lineH > rc.Y + rc.Height + 1.0f) { return; }   // a resize is already on its way
        g.DrawString(text.c_str(), -1, &subFont, RectF(rc.X + pad, nextY, rc.Width - 2 * pad, 16.0f * scale_), &nowrap, &grey);
        nextY += lineH;
    };
    if (p.income > 0.0) {
        drawLine(L"Dividend income ~" + FormatMoney(p.income) + L" " + cfg_.portfolioCurrency + L"/yr");
    }
    std::wstring realised;
    if (p.realised != 0.0) { realised += L"Realised " + FormatSignedMoney(p.realised); }
    if (p.received > 0.0) { realised += (realised.empty() ? L"" : L"   ") + std::wstring(L"Dividends received ") + FormatMoney(p.received); }
    if (!realised.empty()) { drawLine(realised); }
    if (p.cash != 0.0) {
        drawLine(L"Cash " + FormatMoney(p.cash) + L"   With cash " + FormatMoney(p.value + p.cash));
    }
}

void App::PaintNews(Graphics& g) {
    if (newsRect_.bottom <= newsRect_.top) { return; }
    const Theme& th = *theme_;
    const RectF rc = ToRectF(newsRect_);
    Pen divider(th.listDivider, 1.0f);
    g.DrawLine(&divider, rc.X, rc.Y, rc.X + rc.Width, rc.Y);
    const Font labelFont = MakeFont(8.5f, scale_);
    const Font rowFont   = MakeFont(9.5f, scale_);
    SolidBrush grey(th.textMuted);
    SolidBrush dark(th.text);
    StringFormat left;
    left.SetFormatFlags(StringFormatFlagsNoWrap);
    left.SetTrimming(StringTrimmingEllipsisCharacter);
    if (!HasStocks()) { return; }
    const NewsCache& nc = (*news_)[selected_];
    std::wstring title = L"News · " + cfg_.stocks[selected_].symbol;
    if (!nc.valid) { title += L"  (loading…)"; }
    else if (!nc.error.empty()) { title += L"  (" + nc.error + L")"; }
    else if (nc.count == 0) { title += L"  (no headlines)"; }
    g.DrawString(title.c_str(), -1, &labelFont, RectF(rc.X, rc.Y + 5.0f * scale_, rc.Width, 16.0f * scale_), &left, &grey);
    const float rowH = static_cast<float>(Px(kNewsRowH));
    float y = rc.Y + 22.0f * scale_;
    for (size_t i = 0; i < nc.count && i < kMaxNews; ++i) {
        if (y + rowH > rc.Y + rc.Height) { break; }
        const NewsItem& item = nc.items[i];
        std::wstring line;
        if (item.time > 0) { line += FormatDate(item.time, 0, DateStyle::DayMonth) + L"  "; }
        if (!item.publisher.empty()) { line += item.publisher + L"  —  "; }
        line += item.title;
        g.DrawString(line.c_str(), -1, &rowFont, RectF(rc.X, y, rc.Width, rowH), &left, &dark);
        y += rowH;
    }
}

void App::PaintStats(Graphics& g) {
    const Theme& th = *theme_;
    const RectF rc = ToRectF(statsRect_);
    Pen divider(th.listDivider, 1.0f);
    g.DrawLine(&divider, rc.X, rc.Y, rc.X + rc.Width, rc.Y);
    if (!HasStocks()) { return; }
    assert(selected_ < cfg_.stockCount);
    const QuoteData& sum = (*summaries_)[selected_];
    if (!sum.valid) { return; }

    const QuoteMeta& m = sum.meta;
    const Series&    s = sum.series;
    const Candle*    today = nullptr;
    if (s.count > 0 && m.marketTime > 0 &&
        LocalDay(s.pts[s.count - 1].time, m.gmtOffsetSec) == LocalDay(m.marketTime, m.gmtOffsetSec)) {
        today = &s.pts[s.count - 1];
    }
    const PriceChange pc = ComputeChange(sum);
    const QuoteStats* qs = nullptr;
    for (size_t i = 0; i < quoteCount_ && i < kMaxStocks; ++i) {
        if (SameSymbol((*quotes_)[i].symbol, cfg_.stocks[selected_].symbol)) { qs = &(*quotes_)[i]; }
    }
    const std::wstring dash = L"-";
    std::wstring yield = dash;
    if (qs != nullptr && qs->dividendYieldPct > 0.0) {
        yield = FormatPrice(qs->dividendYieldPct) + L"%";
        if (qs->dividendRate > 0.0) { yield += L" (" + FormatPrice(qs->dividendRate) + L")"; }
    } else {
        const double div = TrailingDividends(selected_);
        if (!std::isnan(div) && div > 0.0 && pc.valid && pc.last > 0.0) {
            yield = FormatPrice(div / pc.last * 100.0) + L"% (" + FormatPrice(div) + L")";
        }
    }
    std::wstring open = today ? FormatPrice(today->open) : dash;
    if (open == dash && qs != nullptr && qs->open > 0.0) { open = FormatPrice(qs->open); }

    struct Cell { const wchar_t* label; std::wstring value; };
    const std::array<Cell, 12> cells = {{
        { L"Open",         open },
        { L"High",         m.dayHigh > 0.0 ? FormatPrice(m.dayHigh) : (today ? FormatPrice(today->high) : dash) },
        { L"Low",          m.dayLow  > 0.0 ? FormatPrice(m.dayLow)  : (today ? FormatPrice(today->low)  : dash) },
        { L"Prev close",   pc.valid ? FormatPrice(pc.prev) : dash },
        { L"Volume",       m.dayVolume > 0.0 ? FormatVolume(m.dayVolume) : (today ? FormatVolume(today->volume) : dash) },
        { L"Avg vol (3M)", (qs && qs->avgVolume3M > 0.0) ? FormatVolume(qs->avgVolume3M) : dash },
        { L"52W high",     m.wk52High > 0.0 ? FormatPrice(m.wk52High) : dash },
        { L"52W low",      m.wk52Low  > 0.0 ? FormatPrice(m.wk52Low)  : dash },
        { L"Market cap",   qs ? FormatCompact(qs->marketCap) : dash },
        { L"P/E (TTM)",    qs ? FormatRatio(qs->trailingPE) : dash },
        { L"Fwd P/E",      qs ? FormatRatio(qs->forwardPE) : dash },
        { L"Div yield",    yield },
    }};

    const Font labelFont = MakeFont(8.5f, scale_);
    const Font valueFont = MakeFont(11.0f, scale_, FontStyleBold);
    SolidBrush grey(th.textMuted);
    SolidBrush dark(th.text);
    const float cellW = rc.Width / 4.0f;
    const float rowH  = (rc.Height - 8.0f * scale_) / 3.0f;
    for (size_t i = 0; i < cells.size(); ++i) {
        const float cx = rc.X + static_cast<float>(i % 4) * cellW;
        const float cy = rc.Y + 6.0f * scale_ + static_cast<float>(i / 4) * rowH;
        g.DrawString(cells[i].label, -1, &labelFont, PointF(cx, cy), &grey);
        g.DrawString(cells[i].value.c_str(), -1, &valueFont, PointF(cx, cy + 13.0f * scale_), &dark);
    }
}

void App::PaintStatus(Graphics& g) {
    const Font font = MakeFont(8.5f, scale_);
    SolidBrush grey(theme_->textMuted);
    StringFormat fmt;
    fmt.SetLineAlignment(StringAlignmentCenter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    std::wstring text = status_;
    int64_t nextOpen = INT64_MAX;
    if (MarketsClosed(nextOpen)) {
        const int64_t now  = UnixNow();
        const int64_t wait = static_cast<int64_t>(cfg_.closedRefreshSeconds) - (now - lastRefresh_);
        int64_t next = (wait > 0) ? wait : 0;
        if (nextOpen != INT64_MAX && nextOpen - now < next) { next = nextOpen - now; }
        text += L"   ·   markets closed, next check in ";
        text += (next >= 120) ? std::to_wstring(next / 60) + L" min" : std::to_wstring(next > 0 ? next : 0) + L" s";
        if (nextOpen != INT64_MAX) { text += L" (opens " + FormatDate(nextOpen, LocalOffsetSec(), DateStyle::DayTime) + L")"; }
    } else {
        text += L"   ·   auto-refresh every " + std::to_wstring(cfg_.refreshSeconds) + L" s";
    }
    g.DrawString(text.c_str(), -1, &font, ToRectF(statusRect_), &fmt, &grey);
}

void App::PaintGroupHeader(Graphics& g, const RECT& rcItem, const wchar_t* label) {
    assert(label != nullptr);
    const Theme& th = *theme_;
    const RectF rc = ToRectF(rcItem);
    SolidBrush bg(th.bg);
    g.FillRectangle(&bg, rc);
    Pen divider(th.listDivider, 1.0f);
    g.DrawLine(&divider, rc.X, rc.Y + rc.Height - 1, rc.X + rc.Width, rc.Y + rc.Height - 1);
    const Font font = MakeFont(8.5f, scale_, FontStyleBold);
    SolidBrush grey(th.textMuted);
    StringFormat fmt;
    fmt.SetLineAlignment(StringAlignmentCenter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    const float pad = 8.0f * scale_;
    g.DrawString(label, -1, &font, RectF(rc.X + pad, rc.Y, rc.Width - pad, rc.Height), &fmt, &grey);
}

void App::PaintListItem(Graphics& g, const RECT& rcItem, size_t index, bool selected) {
    assert(index < cfg_.stockCount);
    const StockEntry& entry = cfg_.stocks[index];
    const QuoteData&  sum   = (*summaries_)[index];
    const Theme&      th    = *theme_;
    const RectF rc = ToRectF(rcItem);
    const bool alerting = alerts_[index].aboveActive || alerts_[index].belowActive;

    SolidBrush bg(selected ? th.listSel : (alerting ? th.alertBg : th.listBg));
    g.FillRectangle(&bg, rc);
    Pen divider(th.listDivider, 1.0f);
    g.DrawLine(&divider, rc.X, rc.Y + rc.Height - 1, rc.X + rc.Width, rc.Y + rc.Height - 1);

    const Font symFont   = MakeFont(10.5f, scale_, FontStyleBold);
    const Font subFont   = MakeFont(8.5f, scale_);
    const Font priceFont = MakeFont(10.5f, scale_);
    SolidBrush dark(th.text);
    SolidBrush grey(th.textMuted);
    const float pad = 8.0f * scale_;
    StringFormat left;
    left.SetFormatFlags(StringFormatFlagsNoWrap);
    left.SetTrimming(StringTrimmingEllipsisCharacter);
    StringFormat right;
    right.SetAlignment(StringAlignmentFar);
    right.SetFormatFlags(StringFormatFlagsNoWrap);

    const float textW = rc.Width * 0.6f;
    std::wstring sym = entry.symbol;
    const double held = PositionOf(index).qty;
    if (held > 0.0) { sym += L"  · " + FormatMoney(held) + L" sh"; }
    if (alerting) { sym += L"  ⚠"; }
    g.DrawString(sym.c_str(), -1, &symFont, RectF(rc.X + pad, rc.Y + 5.0f * scale_, textW, 18.0f * scale_), &left, &dark);
    g.DrawString(entry.name.c_str(), -1, &subFont, RectF(rc.X + pad, rc.Y + 24.0f * scale_, textW, 16.0f * scale_), &left, &grey);

    const RectF priceRc(rc.X, rc.Y + 5.0f * scale_, rc.Width - pad, 18.0f * scale_);
    const RectF chgRc(rc.X, rc.Y + 24.0f * scale_, rc.Width - pad, 16.0f * scale_);
    if (!sum.valid) {
        const std::wstring msg = sum.error.empty() ? L"…" : L"error";
        g.DrawString(msg.c_str(), -1, &subFont, chgRc, &right, &grey);
        return;
    }
    const PriceChange pc = ComputeChange(sum);
    if (!pc.valid) { return; }
    g.DrawString(FormatPrice(pc.last).c_str(), -1, &priceFont, priceRc, &right, &dark);
    SolidBrush chgBrush(pc.change >= 0.0 ? th.up : th.down);
    g.DrawString(FormatChange(pc.change, pc.pct).c_str(), -1, &subFont, chgRc, &right, &chgBrush);
}

} // namespace st
