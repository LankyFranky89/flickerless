// Flickerless: portable logic for the updater (see update.h): reading GitHub's answer about
// the latest release, and comparing versions. Unit-tested in tests/update_test.cpp.
#pragma once
#include <string>
#include <vector>

#include "games_core.h"   // JsonString

namespace update {

const wchar_t* const kVersion = L"1.1.0";   // this build; keep in step with res/app.rc
const wchar_t* const kRepo = L"LankyFranky89/flickerless";

// "v1.2.10" or "1.2.10" -> {1, 2, 10}. Anything after the numbers ("-beta") is ignored.
inline std::vector<int> ParseVersion(const std::wstring& text) {
    std::vector<int> parts;
    size_t i = (!text.empty() && (text[0] == L'v' || text[0] == L'V')) ? 1 : 0;
    while (i < text.size() && text[i] >= L'0' && text[i] <= L'9') {
        int n = 0;
        while (i < text.size() && text[i] >= L'0' && text[i] <= L'9' && n < 100000) n = n * 10 + (text[i++] - L'0');
        parts.push_back(n);
        if (i < text.size() && text[i] == L'.') i++;
        else break;
    }
    return parts;
}

// True if `candidate` is a later version than `current`. 1.2 equals 1.2.0.
inline bool Newer(const std::wstring& candidate, const std::wstring& current) {
    std::vector<int> a = ParseVersion(candidate), b = ParseVersion(current);
    if (a.empty()) return false;
    while (a.size() < b.size()) a.push_back(0);
    while (b.size() < a.size()) b.push_back(0);
    return a > b;
}

struct Release {
    std::wstring version;   // the tag, e.g. "v1.2.0"
    std::wstring url;       // where to download Flickerless.exe
    std::wstring sha256;    // its digest in lower-case hex, if GitHub gave one
    bool draft = false, prerelease = false;
};

// Reads GitHub's /releases/latest answer. False if it has no tag or no Flickerless.exe.
inline bool ParseRelease(const std::wstring& json, Release* release) {
    release->version = games::JsonString(json, L"tag_name");
    release->draft = json.find(L"\"draft\": true") != std::wstring::npos || json.find(L"\"draft\":true") != std::wstring::npos;
    release->prerelease =
        json.find(L"\"prerelease\": true") != std::wstring::npos || json.find(L"\"prerelease\":true") != std::wstring::npos;
    release->url.clear();
    release->sha256.clear();
    // each asset is an object with a "name", a "digest" (newer GitHub) and a "browser_download_url"
    size_t at = 0;
    const std::wstring key = L"\"browser_download_url\"";
    while ((at = json.find(key, at)) != std::wstring::npos) {
        std::wstring url = games::JsonString(json.substr(at), L"browser_download_url");
        // the asset object around it: from the previous '{' to here holds its name and digest
        size_t start = json.rfind(L'{', at);
        std::wstring object = start == std::wstring::npos ? L"" : json.substr(start, at - start);
        size_t end = json.find(L'}', at);
        if (end != std::wstring::npos) object += json.substr(at, end - at);
        at += key.size();
        std::wstring lower = games::LowerAscii(url);
        if (!games::EndsWith(lower, L"/flickerless.exe")) continue;
        if (lower.compare(0, 19, L"https://github.com/") != 0) continue;   // only GitHub's own download links
        release->url = url;
        std::wstring digest = games::LowerAscii(games::JsonString(object, L"digest"));
        if (digest.compare(0, 7, L"sha256:") == 0 && digest.size() == 7 + 64) release->sha256 = digest.substr(7);
        break;
    }
    return !release->version.empty() && !release->url.empty();
}

}  // namespace update
