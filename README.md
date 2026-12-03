# StockTool

[![Release][release-badge]][release-latest]

[release-badge]: https://img.shields.io/badge/release-v0.12.0-blue
[release-latest]: https://github.com/Flinterpop/StockTool/releases/latest

*Last updated: 3 Dec 2026*

A Win32 C++ desktop app that tracks configurable watch lists of stocks and funds and shows the usual quote-page views: price chart (line or candles) with range presets, SMA/Bollinger/RSI indicators, dividend markers, a 1Y/5Y trend inset, a compare-all overlay, volume bars, hover crosshair, day/52-week/fundamentals stats, a headlines pane, holdings with a currency-converted portfolio total, price alerts, CSV export, a tray icon and a light/dark theme. No MFC, no frameworks — plain Win32, GDI+, WinHTTP, and `nlohmann/json` from vcpkg.

## Installing

- **Installer:** run `StockTool-<version>-setup.exe` from the release. It installs to Program Files with a Start-menu entry (desktop and sign-in-startup shortcuts optional). The config then lives in `%ProgramData%\StockTool\stocktool.cfg`, one for every user of the PC (an older version's `%APPDATA%\StockTool` copy is moved there on first run), unless you choose a data folder (below).
- **Portable:** unzip `StockTool-<version>-win64.zip` anywhere and run `StockTool.exe`; the config sits next to the exe.
- **Updating:** **Help > Check for updates...** asks GitHub for the latest release and, if it is newer, shows its notes and offers to update. An installed copy downloads the new setup, closes, and the setup installs it and starts StockTool again. A portable copy downloads the zip, takes only `StockTool.exe` out of it (your `stocktool.cfg` is left alone), swaps it in and restarts. Nothing is checked unless you ask.

## Configuration

`stocktool.cfg` is a plain INI file (read with `GetPrivateProfile*`, so keep it ASCII). You rarely need to edit it by hand: the **Ticker** and **List** menus, the buttons under the watch list and **View > Theme** all write through to it, and **Reload cfg** re-reads it after a hand edit without a restart.

```ini
[settings]
refresh_seconds=60        ; 10..3600, while a market in the list is open
closed_refresh_seconds=900 ; 60..3600, while every market in the list is closed
default_range=1Y          ; 1D 5D 1M 6M YTD 1Y 5Y MAX (the last-used range wins once saved)
inset_range=5Y            ; trend inset: 5Y or 1Y
theme=system              ; system | light | dark
start_minimized=0
minimize_to_tray=0
portfolio_currency=CAD    ; portfolio totals are converted into this
benchmark=^GSPTSE         ; index overlaid by View > Benchmark index (^GSPC = S&P 500)
url_template=https://query1.finance.yahoo.com/v8/finance/chart/{symbol}?range={range}&interval={interval}&includePrePost=false&events=div
quote_url_template=https://query2.finance.yahoo.com/v7/finance/quote?symbols={symbols}&crumb={crumb}
search_url_template=https://query2.finance.yahoo.com/v1/finance/search?q={query}&quotesCount=12&newsCount=0&listsCount=0
news_source=google        ; google | yahoo | none
news_url_template=https://query2.finance.yahoo.com/v1/finance/search?q={symbol}&quotesCount=0&newsCount=8&listsCount=0
news_rss_template=https://news.google.com/rss/search?q={query}&hl=en-CA&gl=CA&ceid=CA:en
fallback_provider=tmx     ; tmx | none — second chart source when Yahoo fails
tmx_url=https://app-money.tmx.com/graphql

[stocks]                  ; the default watch list
RY.TO=Royal Bank of Canada
DOL.TO=Dollarama Inc.

[stocks.Banks]            ; an extra watch list (List > New list...)
TD=Toronto-Dominion Bank

[holdings]                ; symbol=shares,average cost   (shared by all lists)
RY.TO=100,250

[alerts]                  ; symbol=above,below  (0 = unset)
RY.TO=300,0

[currency]                ; symbol=CAD  override when the provider labels a listing oddly
0P0000A30L=CAD

[transactions]            ; SYMBOL.N=YYYY-MM-DD,shares,price   (negative shares = sell)
RY.TO.1=2024-03-01,100,132.50
RY.TO.2=2025-06-12,-40,175.00

[symbol_map]              ; broker symbol=watch-list symbol, for File > Import from TD
TDB902=0P0000A30L

[cash]                    ; watch list=uninvested cash counted in that list's total
(default)=22747.06

[monitor]                 ; symbol=1: in the Monitor group, above Watching (Ticker > Monitor closely); shared by every list
RY.TO=1

[state]                   ; written by the app on exit: window placement, range, toggles, selection, list

[location]                ; File > Data folder...: where the watch lists live (this PC's own file only)
data_folder=D:\Dropbox\Apps\StockTool
```

### Sharing the config between PCs (data folder)

**File > Data folder...** keeps the config in a folder you choose: one in Dropbox, say, so the same watch lists, holdings, transactions, settings and portfolio history follow you to your other PCs.

- Choosing a folder with no config in it copies the one you are using there (with `portfolio-history.csv`) and uses it from then on. Choosing one that already has a `stocktool.cfg` (another PC put it there) uses that one instead, after asking.
- Which folder is this PC's own setting: `[location] data_folder=` in this PC's `stocktool.cfg`, which also keeps `[state]` (window placement, range, toggles), since screens differ between PCs. Another PC's Dropbox may be on another drive, so each PC chooses the folder once.
- A change made on another PC (or by hand) shows up within a few seconds, without **Reload cfg**: the file is looked at every 3 seconds while a dialog is not open.
- If the folder has no config at startup (a drive not there, Dropbox not running), StockTool says so and offers **Retry**, or **Cancel** to use this PC's own config for that session. Nothing is created in the folder.
- **File > Use this PC's config** goes back to this PC's own file, with the watch lists it had when the data folder was chosen; the data folder's config is left as it is.
- Two PCs running at once both write into the one file. Holdings, alerts, transactions and settings are written key by key, so changes to different tickers both survive. Adding, removing or reordering tickers rewrites the list from what this PC shows, so give a change from the other PC a few seconds to arrive first. If both save in the same moment Dropbox keeps a "conflicted copy" beside the file (`stocktool (<PC>'s conflicted copy <date>).cfg`, or the same for `portfolio-history.csv`). StockTool never reads one, but at startup it lists any it finds in a warning: compare each with the real file, carry across what is missing, then delete it. The check is made only at startup, not while running.

- Symbols use Yahoo Finance notation: `.TO` for TSX, `.V` for TSX Venture, bare symbol for NYSE/Nasdaq; class shares use a dash (`BRK-B`, `RCI-B.TO`). Canadian **mutual funds** are not listed under their fund codes (`TDB902` finds nothing) — search by name in the Add dialog and pick the fund; the symbol is a Morningstar-style ID such as `0P000071WA.TO` (TD Canadian Index – e, i.e. TDB900). Funds have a daily NAV only, so intraday ranges are empty and volume/open/high/low show `-`.
- Up to 32 symbols per list, up to 8 lists. The order in a `[stocks...]` section is the list order (Ticker > Move up/down rewrites the section). Holdings, alerts, currency overrides and transactions are keyed by symbol and shared by every list that contains it. When a symbol has transactions they take precedence over its `[holdings]` line: shares and average cost are computed from the buys and sells.
- `url_template` (chart bars) is substituted with `{symbol}`, `{range}` and `{interval}` (`events=div` is appended if missing, for dividends); `quote_url_template` (fundamentals) with `{symbols}` and `{crumb}`; `search_url_template` with `{query}`. News comes from `news_source`: **google** (default) uses `news_rss_template` — Google News RSS, Canadian English edition, searched by the ticker's display name in quotes (falling back to the symbol), which pulls in the Globe and Mail, Financial Post, BNN Bloomberg, CBC, Canadian Press and the wires; **yahoo** uses `news_url_template` (`{symbol}`), Yahoo's own tagging; **none** turns the pane off. Change the `hl`/`gl`/`ceid` parameters for another edition.

## Building and testing

Requires Visual Studio 2026 (MSVC), CMake 3.25+, and vcpkg at `C:\vcpkg` with `nlohmann-json` and `catch2` for `x64-windows-static`. Inno Setup 6 is needed only to build the installer.

```powershell
cmake --preset default
cmake --build --preset release      # or: --preset debug
build\Release\StockTool.exe
build\Release\stocktool_tests.exe   # Catch2 unit tests
ISCC.exe /DAppVersion=0.12.0 installer\StockTool.iss   # -> installer\Output\StockTool-0.12.0-setup.exe
```

The build uses `/W4 /WX /permissive-` and the static CRT (vcpkg `x64-windows-static`), so the exe has no VC++ redistributable dependency. The first build seeds `stocktool.cfg` next to the exe; later builds leave it alone, because the app writes holdings, alerts and window state back into it. The UI-free parts (config, parsers, indicators, formatting, chart geometry, themes) are a static library (`stocktool_core`) shared by the app and the tests.

## Releasing

`release.ps1` does the whole thing, and refuses to continue when a check fails:

```powershell
.\release.ps1                       # verify the current version, build, test, package
.\release.ps1 -Version x.y.z        # bump the three version-bearing files first
.\release.ps1 -Version x.y.z -Publish -NotesFile notes.md   # ... then commit, tag, push, create the release
```

The version is set once, in `project(StockTool VERSION x.y.z)` in `CMakeLists.txt`; it flows into the window title, the HTTP `User-Agent`, and the exe's `VERSIONINFO` resource (`src/StockTool.rc`). The only other copies are the badge at the top of this README and the `/DAppVersion=` passed to `ISCC.exe`, and `-Version` rewrites all three together.

What it checks, each because it once went wrong:

- **Version lockstep** — every `x.y.z` in the three version-bearing files is this release (bar the installer's `0.0.0` fallback), no tracked file names a StockTool build of another version, and the built exe's `VERSIONINFO` matches.
- **Markdown encoding** — every tracked `.md` is valid UTF-8, has no BOM, and contains no double-encoded text. A PowerShell `Get-Content`/`Set-Content` round-trip once turned this README's em dashes into mojibake and shipped it.
- **A running instance** — an open `StockTool.exe` makes the linker fail, and the release would otherwise package a stale exe. Pass `-AllowRunning` to reuse the existing build deliberately.
- **Tests** — `stocktool_tests.exe` must pass; there is no skip switch.
- **No VC runtime dependency** — `dumpbin /dependents` must show no `VCRUNTIME`, `MSVCP` or `api-ms-win-crt`.
- **Artifact contents** — the zip must hold exactly `StockTool.exe`, `stocktool.cfg` and `README.md`; the packaged README is re-checked for mojibake; and the shipped `stocktool.cfg` must have no entries under `[holdings]`, `[transactions]`, `[alerts]` or `[cash]`, so no positions or balances can leave with a build.

(The examples use `x.y.z` deliberately: a real version number in this file would be flagged by the lockstep check above.)

Artifacts land in `dist\` (zip) and `installer\Output\` (installer), both ignored by git. Publishing is a separate, explicit step: without `-Publish` the script builds and verifies but touches neither git nor GitHub.

## Layout of the code

| File | Role |
|---|---|
| `src/main.cpp` | Entry point: DPI awareness, GDI+ start/stop, creates `App`. |
| `src/app.*` | Main window, menus, tabs, toolbar, controls, layout, tooltips, tray icon, alerts, portfolio/FX, news pane, CSV export/import, market-hours refresh, painting. |
| `src/dialogs.*` | Add/Edit ticker (with search), Holding, Transactions, Alerts, list-name and import-confirmation dialogs. |
| `src/help.*`, `src/help.rtf` | The in-app user guide window (RichEdit) and its text, plus the data-source health window. |
| `src/chart.*` | GDI+ renderer: price grid, date axis, line/area or candles, SMA/Bollinger overlays, RSI pane, volume, dividend markers, last-price tag, trend inset, compare overlay, rebased benchmark line, hover tooltip — and the portfolio-history chart. |
| `src/indicators.*` | SMA, Bollinger bands, RSI (pure functions, unit-tested). |
| `src/position.*` | Average-cost (ACB) accounting over transactions: shares, cost base, realised gain, dividends received. |
| `src/brokerimport.*` | TD WebBroker CSV import: header detection, tolerant number/date parsing, broker-to-Yahoo symbol mapping, and the import plan applied to the config. |
| `src/history.*` | `portfolio-history.csv` beside the config: one value/cost row per watch list per day. |
| `src/theme.*` | Light/dark palettes, Windows theme preference, compare-series colours. |
| `src/weekly.*` | Weekly 3D core (UI-free, unit-tested): slices bars into a week x time-of-week grid, per-weekday move and volume statistics, the camera and projection, and the waterfall / surface / Week 2D renderers. |
| `src/weeklywnd.*` | The View > Weekly 3D window: range, style and value buttons, rotate/zoom/step input, its own fetch slot, and a cached back buffer. |
| `src/fetcher.*` | Worker thread with a bounded job queue (summary, chart, inset, benchmark, fundamentals, search, FX, news); posts `WM_APP_*` messages to the UI thread; cookie/crumb handshake for fundamentals; per-endpoint health, HTTP 429 backoff, and the TMX Money / Bank of Canada fallbacks. |
| `src/http.*` | Blocking HTTPS GET and POST on WinHTTP with a persistent session (cookies). |
| `src/update.*` | Help > Check for updates, UI-free and unit-tested: versions, GitHub's latest-release answer, the asset names `release.ps1` publishes. |
| `src/updater.*` | Its Windows half: download, the portable exe swap (only `StockTool.exe` from the zip), the installed copy's setup run after exit, clean-up. `STOCKTOOL_UPDATE_URL` points it at a test server. |
| `src/quote_parser.*` | Provider JSON to `QuoteData` (meta, trading session, OHLCV bars, dividends), `QuoteStats`, `SearchHit`, `NewsItem`; the TMX Money reply and its symbol mapping; a small RSS reader for Google News. |
| `src/config.*` | `stocktool.cfg` reading/writing: settings, watch lists, holdings, transactions, alerts, currency overrides, symbol map, cash, monitor flags, view state; config path resolution. Also the list-row order (Monitor first). |
| `src/textfmt.*` | Price/money/percent/compact/date formatting, ISO dates. |
| `src/common.h` | Fixed-capacity data types, the range presets and the market-open test. |
| `src/gdiplus_inc.h` | The one place GDI+ is included, with `NOMINMAX` and `<objidl.h>` ordered so it compiles under `WIN32_LEAN_AND_MEAN`. |
| `src/StockTool.rc`, `src/resource.h` | Version resource, app icon (`src/StockTool.ico`), menu and dialog templates. |
| `installer/StockTool.iss` | Inno Setup script. |
| `cmake/copy_if_missing.cmake` | Seeds the config next to the exe on the first build only. |
| `tools/make_icon.py` | Regenerates the multi-size `.ico` with Pillow: `python tools/make_icon.py`. |
| `tests/*.cpp` | Catch2 tests for the core library: config, broker import, history, position, quote parsers, indicators, chart geometry, formatting. |

Notes:

- Fetch kinds: a **summary** (`5d` daily bars) per symbol feeds the list, tray tooltip, portfolio and stats; a **chart** fetch per symbol/range feeds the plot (all symbols when Compare is on); an **inset** fetch (5Y/1Y, with dividend events) feeds the trend box and the dividend-income estimate; a **benchmark** fetch supplies the index line; one batch **quote** fetch feeds market cap / P/E / yield; **FX** fetches (`USDCAD=X` etc.) convert holdings into the portfolio currency; **news** fetches feed the headlines pane. Jobs carry their symbol and fully built URL, and results echo the symbol, so the worker never reads configuration and a list change mid-fetch cannot put data in the wrong row.
- Charts and trend insets are cached per ticker and prefetched in the background after the selected ticker loads, so switching tickers is instant; a selection also queues a silent refresh, which only repaints if the data actually changed. The rendered chart is kept in its own bitmap and only the hover crosshair is redrawn per mouse move.
- The fundamentals endpoint needs a session cookie and a "crumb"; the worker obtains both on first use and retries once with a fresh crumb on 401/403. If the provider changes this, fundamentals show `-` and the status line says why; the chart still works.
- Day change is derived from the daily bars: if the newest bar is today's, previous close is the bar before it; otherwise the newest bar is the previous close. Dividend income is the trailing 365 days of ex-dividend amounts times shares held.
- Alerts fire once when the price crosses the level (tray balloon + status line + amber row), and re-arm when it crosses back.
- Positions come from `[transactions]` when a symbol has any, otherwise from its `[holdings]` line; the portfolio strip sizes itself to the lines it needs (income, realised, cash) and is re-laid out whenever arriving data changes that count.
- A failed chart request falls back to TMX Money (daily bars only) and a failed CAD exchange rate to the Bank of Canada; data that came from a fallback is labelled in the header, the status line and the health window.
- Per-monitor DPI v2 aware; everything is laid out from a DPI scale factor. Dark mode covers the client area, title bar and buttons; the Win32 menu bar and dialogs stay light.
- Written to the NASA/JPL Power of 10 style: fixed-size arrays (`kMaxStocks`, `kMaxPoints`, `kMaxLists`), bounded loops, asserts on preconditions, no recursion, warnings as errors. The only unbounded loops are the message pump and the worker's service loop, both of which end on shutdown.

## Usage

- Click a symbol to select it; range buttons (or **Ctrl+1…8**) switch the chart range; **Candles** toggles line/candlestick; **Compare** overlays every ticker as % change over the range; **Refresh (F5)** re-fetches everything now. Prices auto-refresh every `refresh_seconds` while any market in the list is open; once every exchange in the list has closed (the provider reports each ticker's regular session) the app drops to `closed_refresh_seconds` (15 min by default), refreshes again the moment a known session opens, and says so in the header (**Market open / closed**) and the status line (**markets closed, next check in …**). F5 always refreshes.
- **View** menu: SMA 20, SMA 50, Bollinger bands (20, 2σ), RSI (14) pane, the trend inset, the news pane, the **benchmark index** (the `benchmark` symbol, S&P/TSX Composite by default, rebased to the chart's first close and drawn as a dashed line; hover shows both % changes), theme (system/light/dark) and minimize-to-tray. All toggles are remembered. The **toolbar** across the top of the chart area holds the same plot toggles as buttons (Candles, Compare, SMA 20, SMA 50, Bollinger, RSI, Inset, News, Bench, History); it and the menu stay in sync.
- **View > Portfolio history** (the **History** button) replaces the price chart with the active list's portfolio value over time: value (solid), cost base (dotted) and the benchmark rebased to the first value in view (dashed), with the range buttons choosing the window and a hover tooltip per day. The value is recorded once a day, in `portfolio-history.csv` next to the config (`date,list,value,cost,currency`, one row per list per day, the last value of the day wins), whenever StockTool is running with holdings and every price and FX rate is in; there is nothing to see until a second day has been recorded.
- **Tooltips** explain every button (and each range button's interval and shortcut). The ones over the **portfolio strip** and the **header** are built on the spot and list the full figures — value, today, cost, unrealised, realised, dividends received and income — which is where to look when a panel is too narrow to show them all.
- **Help > User guide (F1)** opens an in-app guide (`src/help.rtf`, embedded as a resource): a quick start, what SMA, Bollinger bands and RSI mean, what the benchmark index is and how to read it, and a step-by-step walkthrough of setting up and using the portfolio.
- The trend inset can be **dragged** anywhere inside the plot; its position is remembered. Green **D** markers on the chart are ex-dividend dates; hover for the amount.
- **Add… (Ctrl+N / Ctrl+F)** has a search box: type a company name or partial symbol and pick from the results — the fields fill in; double-click adds straight away. The dialog stays open after each add; **Close** (or Esc) dismisses it. A currency code can be entered to override what the provider reports for that listing.
- **Ticker** menu (also right-click on the list): **Add…**, **Edit… (F2, or double-click a row)**, **Remove**, **Move up/down (Ctrl+Up/Down)**, **Holding…** (shares + average cost → portfolio strip above the list, converted into `portfolio_currency`, with a dividend-income estimate and, when `[cash]` has a figure for the list, an uninvested-cash line and a with-cash total; holding line in the header), **Transactions…** (dated buys and sells; average cost, cost base, unrealised and realised gain and dividends received are computed from them and replace the manual holding) and **Alerts…** (price above/below).
- **Ticker > Monitor closely (Ctrl+M)**, also on the right-click menu, moves the selected ticker into a **Monitor** group at the top of the list, above the rest under **Watching**; again moves it back. Both groups are on screen together, all of it keeps refreshing, and the portfolio strip covers the whole list. Move up/down stay inside a group. The headings appear once something is monitored, so a list that does not use them looks as it always did. The flag belongs to the symbol, in every list that has it (`[monitor]`).
- **List** menu / tabs above the watch list: **New list…**, **Rename list…**, **Delete list**, and one entry per list to switch. The default list cannot be renamed or deleted. The portfolio strip covers the active list.
- **Week separators** (View menu, on by default, remembered): on the daily-bar ranges up to a year (1M, 6M, YTD, 1Y), where weekends are left out of the x axis, a dashed line marks each change of Monday-to-Sunday week in the exchange's local time, so a holiday Monday or Friday still gets its line.
- **Ticker > Move to list** (also on the right-click menu) moves the selected ticker to the end of another list; so does dragging its row onto that list's tab (the tab lights up while a drop would land there; Esc cancels). Holdings, transactions, alerts and the Monitor flag are keyed by symbol and go with it. If the target already has the symbol it is only removed from the active list; a full target (32 tickers) is refused, and the default list always keeps at least one ticker.
- **File > Export**: the watch list (symbol, name, currency, last, change, holding, value, 52-week range) or the current chart's bars (date, OHLCV, dividend) as UTF-8 CSV.
- **File > Import from TD (CSV)…** reads a TD Direct Investing (WebBroker) export. An **Activity** export becomes `[transactions]` (buys, sells and dividend reinvestments; dividends, interest, fees and transfers are ignored; a missing price is taken from the net amount); a **Holdings** export becomes `[holdings]` (quantity and average cost, or book value ÷ quantity). The parser finds the header row by its column names (Symbol, Quantity, Price/Average Cost, Trade Date, Transaction Type, Market, Description), so preamble lines and column order do not matter, and it accepts `$1,234.50`, `(12.50)`, and ISO, `MM/DD/YYYY` or `12 Mar 2026` dates; UTF-8, UTF-16 and ANSI files all work. Symbols are mapped to Yahoo notation: `[symbol_map]` first, then a match against every watch list (`RY` → `RY.TO` when that is listed), then the Market column (`CA` → `.TO`, `TSXV` → `.V`). The `Cash` figure in a holdings export's preamble is picked up too and recorded in `[cash]` for the active list, so the strip can show the account's whole balance. A summary is shown before anything is written; rows already recorded are skipped, so re-importing the same file changes nothing, and a checkbox adds symbols that are in no watch list to the current one. Everything a holdings export writes — positions and cash — **replaces** what that symbol or list had, so import one account per watch list if you hold the same stock in two of them. Nothing leaves the machine and no credentials are involved — export from WebBroker (Accounts > Holdings / Activity > Export), then import the file.
- The **news pane** (View > News pane) lists the latest headlines for the selected ticker; click one to open it in your browser. Google News (Canadian edition) by default; `news_source=yahoo` switches to Yahoo's feed.
- Hover over the chart for a crosshair with date, O/H/L/C, volume, dividend and RSI (on 1D and 5D just the time and price at that point); in Compare mode the tooltip lists every ticker's % change at that date.
- **View > Weekly 3D…** (or the **Weekly 3D** button beside Refresh, which also closes it) opens a second window on the selected ticker (it follows the selection) for looking at patterns with a weekly period, such as whether Fridays move more or trade more than other days. The bars are cut into calendar weeks on a common Monday-to-Friday grid (seven days for markets that trade at weekends) and shown three ways: **Waterfall** (one curve per week, oldest at the back, coloured by whether the week closed up or down), **Surface** (a shaded 3D sheet) and **Week 2D** (an ordinary line chart of one week with the week before dashed behind it and volume bars underneath; the mouse wheel or the arrow keys step back through the weeks, Home returns to this week). The values can be **Price**, **% of week** (against the previous week's last close, so the shapes line up) or **Volume**. Under the day columns, Week 2D lists for each weekday across every week loaded the average size of the close-to-close move (with the average signed move in brackets) and its volume against an average day; the largest of each is in bold. Ranges: 1M at 30-minute bars, 3M/6M/1Y at hourly bars, 1Y and 2Y at daily bars. Drag to rotate the 3D views, wheel to zoom, double-click to reset; hover shows the bar under the mouse. Holidays and missing bars hold the last trade (the tooltip says so). The TMX fallback covers only the daily ranges.
- **Help > Data source health…** shows, per endpoint (chart, fundamentals, search, FX, news, crumb), the last HTTP status, latency, time since the last success, consecutive failures and the last error, plus the fetch-queue depth and the config path in use; it refreshes every 2 s. When a provider answers **HTTP 429** (rate limited) the app backs off that endpoint for 1, 2, 4 then 8 minutes, doubling on repeats, and says so in the status bar and the health window.
- **Fallback data source.** When the chart endpoint fails for a ticker (unreachable, HTTP error, rate-limit backoff, unparseable reply) the same bars are fetched from **TMX Money** (`fallback_provider=tmx`, the site behind money.tmx.com): daily/weekly/monthly bars only, so 1D/5D are empty from the fallback, and no fundamentals. Symbols are translated automatically (`RY.TO` → `RY`, `RCI-B.TO` → `RCI.B`, `AAPL` → `AAPL:US`, `^GSPTSE` → `^TSX`); mutual-fund IDs and FX pairs have no equivalent. Data that came from the fallback is labelled in the header (**TMX Money (fallback)**) and the status line, and the health panel has a `tmx-fallback` row. FX rates for CAD pairs fall back to the **Bank of Canada** daily average (Valet API). `fallback_provider=none` turns both off.
- The tray icon's tooltip shows every ticker's last price; left-click shows the window, right-click gives Show / Refresh / Exit.
