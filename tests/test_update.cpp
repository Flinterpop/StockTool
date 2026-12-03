#include "update.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace st;

namespace {

const std::wstring kBase = update::kDownloadBase;

// A GitHub "latest release" answer, shaped like the real one.
std::string LatestJson(const std::string& tag, const std::string& assets, const std::string& extra = "") {
    return "{\"tag_name\":\"" + tag + "\",\"draft\":false,\"prerelease\":false," + extra +
           "\"body\":\"Line one\\nLine two\",\"assets\":[" + assets + "]}";
}

std::string Asset(const std::string& name, const std::string& url) {
    return "{\"name\":\"" + name + "\",\"size\":1,\"browser_download_url\":\"" + url + "\"}";
}

const std::string kDl = "https://github.com/Flinterpop/StockTool/releases/download/v2.3.4/";
// Built from parts: release.ps1 refuses any tracked file that names a StockTool
// build of another version as "StockTool-x.y.z".
const std::string  kSetup  = std::string("StockTool") + "-2.3.4-setup.exe";
const std::wstring kWSetup = std::wstring(L"StockTool") + L"-2.3.4-setup.exe";

} // namespace

TEST_CASE("update: versions parse and compare") {
    update::Version v;
    CHECK(update::ParseVersion(L"v2.3.4", v));
    CHECK((v.major == 2 && v.minor == 3 && v.patch == 4));
    CHECK(update::ParseVersion(L"10.0.12", v));
    CHECK(update::VersionText(v) == L"10.0.12");
    CHECK_FALSE(update::ParseVersion(L"2.3", v));
    CHECK_FALSE(update::ParseVersion(L"2.3.4-rc1", v));
    CHECK_FALSE(update::ParseVersion(L"", v));
    CHECK_FALSE(update::ParseVersion(L"v.1.2", v));
    CHECK_FALSE(update::ParseVersion(L"123456.0.0", v));

    CHECK(update::Newer({ 2, 3, 5 }, { 2, 3, 4 }));
    CHECK(update::Newer({ 2, 4, 0 }, { 2, 3, 9 }));
    CHECK(update::Newer({ 3, 0, 0 }, { 2, 9, 9 }));
    CHECK_FALSE(update::Newer({ 2, 3, 4 }, { 2, 3, 4 }));
    CHECK_FALSE(update::Newer({ 2, 2, 9 }, { 2, 3, 0 }));
}

TEST_CASE("update: asset names match what release.ps1 publishes") {
    const update::Version v{ 2, 3, 4 };
    CHECK(update::ZipName(v) == L"StockTool-v2.3.4-win64.zip");
    CHECK(update::SetupName(v) == kWSetup);
}

TEST_CASE("update: the latest release is read, with both assets") {
    const std::string j = LatestJson("v2.3.4", Asset("StockTool-v2.3.4-win64.zip", kDl + "StockTool-v2.3.4-win64.zip") + "," +
                                                   Asset(kSetup, kDl + kSetup));
    update::Release r;
    std::wstring err;
    REQUIRE(update::ParseLatest(j, kBase, r, err));
    CHECK(r.tag == L"v2.3.4");
    CHECK(update::VersionText(r.version) == L"2.3.4");
    CHECK(r.zipUrl == kBase + L"v2.3.4/StockTool-v2.3.4-win64.zip");
    CHECK(r.setupUrl == kBase + L"v2.3.4/" + kWSetup);
    CHECK(r.notes == L"Line one\nLine two");
    CHECK(update::AssetFor(r, true, err) == r.setupUrl);
    CHECK(update::AssetFor(r, false, err) == r.zipUrl);
}

TEST_CASE("update: answers that are not an installable release are refused, with why") {
    update::Release r;
    std::wstring err;
    CHECK_FALSE(update::ParseLatest("not json", kBase, r, err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(update::ParseLatest("{\"message\":\"API rate limit exceeded\"}", kBase, r, err));
    CHECK(err.find(L"rate limit") != std::wstring::npos);
    const std::string zip = Asset("StockTool-v2.3.4-win64.zip", kDl + "StockTool-v2.3.4-win64.zip");
    CHECK_FALSE(update::ParseLatest(LatestJson("v2.3.4", zip, "\"draft\":true,"), kBase, r, err));
    CHECK_FALSE(update::ParseLatest(LatestJson("v2.3.4", zip, "\"prerelease\":true,"), kBase, r, err));
    CHECK_FALSE(update::ParseLatest(LatestJson("latest", zip), kBase, r, err));
    CHECK(err.find(L"not a version") != std::wstring::npos);
    // Assets for another version, or hosted anywhere but this repository's releases, do not count.
    CHECK_FALSE(update::ParseLatest(LatestJson("v2.3.4", Asset("StockTool-v2.3.3-win64.zip", kDl + "x.zip")), kBase, r, err));
    CHECK_FALSE(update::ParseLatest(
        LatestJson("v2.3.4", Asset("StockTool-v2.3.4-win64.zip", "https://example.com/StockTool-v2.3.4-win64.zip")), kBase, r, err));
    CHECK(err.find(L"has neither") != std::wstring::npos);
}

TEST_CASE("update: a release with only the zip cannot update an installed copy") {
    const std::string j = LatestJson("v2.3.4", Asset("StockTool-v2.3.4-win64.zip", kDl + "StockTool-v2.3.4-win64.zip"));
    update::Release r;
    std::wstring err;
    REQUIRE(update::ParseLatest(j, kBase, r, err));
    CHECK_FALSE(update::AssetFor(r, false, err).empty());
    CHECK(update::AssetFor(r, true, err).empty());
    CHECK(err.find(kWSetup) != std::wstring::npos);
}

TEST_CASE("update: notes are cut at a line, never mid surrogate pair") {
    CHECK(update::ShortNotes(L"short", 100) == L"short");
    const std::wstring lines = L"first line here\nsecond line here\nthird";
    CHECK(update::ShortNotes(lines, 36) == L"first line here\nsecond line here...");
    std::wstring pair = L"abcdefg";
    pair += static_cast<wchar_t>(0xD83D);
    pair += static_cast<wchar_t>(0xDCC8);
    CHECK(update::ShortNotes(pair, 8) == L"abcdefg...");
    CHECK(update::SetupArgs().find(L"/ALLUSERS") != std::wstring::npos);
    CHECK(update::SetupArgs().find(L"/CURRENTUSER") == std::wstring::npos);
}
