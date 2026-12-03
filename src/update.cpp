#include "update.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <cassert>

namespace st::update {
namespace {

using json = nlohmann::json;

constexpr int    kMaxPart   = 9999;
constexpr size_t kMaxAssets = 100;
constexpr size_t kMaxText   = 4096;
constexpr size_t kMaxNotes  = 64u * 1024u;

// One number of a version, up to the next '.' or the end; false on anything but digits.
bool ReadPart(std::wstring_view s, size_t& at, int& out) {
    const size_t start = at;
    out = 0;
    while (at < s.size() && s[at] >= L'0' && s[at] <= L'9' && at - start < 5) {
        out = out * 10 + (s[at] - L'0');
        ++at;
    }
    return at > start && out <= kMaxPart;
}

std::wstring Wide(const std::string& s, size_t maxBytes) {
    if (s.empty() || s.size() > maxBytes) { return {}; }
    std::wstring out(s.size(), L'\0');   // UTF-16 units never exceed UTF-8 bytes
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(),
                                      static_cast<int>(out.size()));
    if (n <= 0) { return {}; }
    out.resize(static_cast<size_t>(n));
    return out;
}

// obj[key] as text; empty when it is missing, not a string, or too long.
std::wstring StringAt(const json& obj, const char* key, size_t maxBytes = kMaxText) {
    assert(key != nullptr);
    if (!obj.is_object()) { return {}; }
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) { return {}; }
    return Wide(it->get_ref<const std::string&>(), maxBytes);
}

bool BoolAt(const json& obj, const char* key) {
    const auto it = obj.find(key);
    return it != obj.end() && it->is_boolean() && it->get<bool>();
}

bool StartsWith(const std::wstring& s, const std::wstring& prefix) {
    return !prefix.empty() && s.size() > prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

} // namespace

bool ParseVersion(std::wstring_view s, Version& out) {
    if (!s.empty() && (s[0] == L'v' || s[0] == L'V')) { s.remove_prefix(1); }
    size_t at = 0;
    Version v;
    if (!ReadPart(s, at, v.major) || at >= s.size() || s[at++] != L'.') { return false; }
    if (!ReadPart(s, at, v.minor) || at >= s.size() || s[at++] != L'.') { return false; }
    if (!ReadPart(s, at, v.patch) || at != s.size()) { return false; }
    out = v;
    return true;
}

bool Newer(const Version& c, const Version& cur) {
    if (c.major != cur.major) { return c.major > cur.major; }
    if (c.minor != cur.minor) { return c.minor > cur.minor; }
    return c.patch > cur.patch;
}

std::wstring VersionText(const Version& v) {
    return std::to_wstring(v.major) + L"." + std::to_wstring(v.minor) + L"." + std::to_wstring(v.patch);
}

std::wstring ZipName(const Version& v)   { return L"StockTool-v" + VersionText(v) + L"-win64.zip"; }
std::wstring SetupName(const Version& v) { return L"StockTool-" + VersionText(v) + L"-setup.exe"; }

bool ParseLatest(std::string_view text, const std::wstring& downloadBase, Release& out, std::wstring& error) {
    assert(!downloadBase.empty());
    const json doc = json::parse(text.begin(), text.end(), nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        error = L"GitHub's answer was not a release.";
        return false;
    }
    Release r;
    r.tag = StringAt(doc, "tag_name");
    if (r.tag.empty()) {
        // GitHub explains a refusal (rate limit, not found) in "message".
        const std::wstring why = StringAt(doc, "message");
        error = why.empty() ? std::wstring(L"GitHub's answer was not a release.") : L"GitHub answered: " + why;
        return false;
    }
    if (BoolAt(doc, "draft") || BoolAt(doc, "prerelease")) {
        error = L"The latest release is not a finished one.";
        return false;
    }
    if (!ParseVersion(r.tag, r.version)) {
        error = L"The latest release's tag (" + r.tag + L") is not a version number.";
        return false;
    }
    const std::wstring zip = ZipName(r.version), setup = SetupName(r.version);
    const auto assets = doc.find("assets");
    if (assets != doc.end() && assets->is_array()) {
        const size_t n = assets->size() < kMaxAssets ? assets->size() : kMaxAssets;
        for (size_t i = 0; i < n; ++i) {
            const json& a = (*assets)[i];
            const std::wstring name = StringAt(a, "name"), url = StringAt(a, "browser_download_url");
            if (name.empty() || !StartsWith(url, downloadBase)) { continue; }   // only from this repository's releases
            if (name == zip) { r.zipUrl = url; }
            if (name == setup) { r.setupUrl = url; }
        }
    }
    if (r.zipUrl.empty() && r.setupUrl.empty()) {
        error = L"The latest release (" + r.tag + L") has neither " + zip + L" nor " + setup + L".";
        return false;
    }
    r.notes = StringAt(doc, "body", kMaxNotes);   // no notes is fine
    assert(!r.tag.empty());
    out = r;
    return true;
}

std::wstring AssetFor(const Release& r, bool installed, std::wstring& error) {
    const std::wstring& url = installed ? r.setupUrl : r.zipUrl;
    if (url.empty()) {
        error = L"The latest release (" + r.tag + L") has no " +
                (installed ? SetupName(r.version) + L", which an installed copy updates from."
                           : ZipName(r.version) + L", which a portable copy updates from.");
    }
    return url;
}

std::wstring ShortNotes(std::wstring_view notes, size_t maxChars) {
    assert(maxChars > 3);
    std::wstring s(notes.substr(0, maxChars));
    if (notes.size() <= maxChars) { return s; }
    const size_t line = s.find_last_of(L'\n');
    if (line != std::wstring::npos && line > maxChars / 2) { s.resize(line); }
    if (!s.empty() && s.back() >= 0xD800 && s.back() < 0xDC00) { s.pop_back(); }   // half a pair
    return s + L"...";
}

// /SILENT shows Setup's progress, so the update is seen happening; /ALLUSERS
// is the house rule for a self-updater (the installer is machine-level only,
// so it changes nothing, but never per user); /STOCKTOOLRESTART=1 has
// installer/StockTool.iss start StockTool again when it is done.
std::wstring SetupArgs() {
    return L"/SILENT /SUPPRESSMSGBOXES /NORESTART /ALLUSERS /STOCKTOOLRESTART=1";
}

} // namespace st::update
