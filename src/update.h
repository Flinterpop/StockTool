// Help > Check for updates: what the latest GitHub release is, and whether it
// is newer than this build. Ported from WeatherTool's src/update.*: the
// repository is public, so the app asks GitHub's API directly over WinHTTP
// and downloads the asset from its public link. This half is UI-free and only
// reads GitHub's answers; src/updater.* puts a release in place.
#pragma once

#include <string>
#include <string_view>

namespace st::update {

constexpr wchar_t kLatestApi[]    = L"https://api.github.com/repos/Flinterpop/StockTool/releases/latest";
// Every asset link must start with this; anything else is refused.
constexpr wchar_t kDownloadBase[] = L"https://github.com/Flinterpop/StockTool/releases/download/";

struct Version {
    int major = 0, minor = 0, patch = 0;
};
// "0.11.1" or "v0.11.1"; false for anything else (a suffix such as "-rc1" included).
bool ParseVersion(std::wstring_view s, Version& out);
bool Newer(const Version& candidate, const Version& current);
std::wstring VersionText(const Version& v);   // "0.11.1"

struct Release {
    std::wstring tag;        // "v0.12.0"
    Version      version;
    std::wstring zipUrl;     // StockTool-v0.12.0-win64.zip's download link, if the release has it
    std::wstring setupUrl;   // StockTool-0.12.0-setup.exe's, if it has it
    std::wstring notes;      // the release's description, as written
};
// The asset names a release of this version carries (release.ps1 makes them).
std::wstring ZipName(const Version& v);
std::wstring SetupName(const Version& v);
// GitHub's answer for the latest release. False, with why, when it is not one
// this app can install: not a release, a draft or prerelease, a tag that is
// not a version, or neither asset. An asset whose link does not start with
// `downloadBase` (kDownloadBase, or a test server's) is ignored.
bool ParseLatest(std::string_view json, const std::wstring& downloadBase, Release& out, std::wstring& error);
// The link this copy updates from: the setup for an installed copy, the zip
// for a portable one. Empty, with why, when the release lacks it.
std::wstring AssetFor(const Release& r, bool installed, std::wstring& error);

// The notes cut to fit a message box: at most maxChars, ending at a line
// where possible, never between the halves of a surrogate pair.
std::wstring ShortNotes(std::wstring_view notes, size_t maxChars);

// What an installed copy passes the new setup: silent, machine-wide, and
// StockTool started again when it is done (installer/StockTool.iss).
std::wstring SetupArgs();

} // namespace st::update
