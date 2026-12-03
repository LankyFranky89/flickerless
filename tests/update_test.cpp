// Flickerless: unit tests for the updater's portable logic (src/update_core.h).
//   g++ -std=c++17 -Wall -Wextra -o update_test tests/update_test.cpp && ./update_test
#include "../src/update_core.h"
#include <cstdio>

using namespace update;

static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            failures++;                                                      \
        }                                                                    \
    } while (0)

int main() {
    CHECK(ParseVersion(L"v1.2.10") == std::vector<int>({ 1, 2, 10 }));
    CHECK(ParseVersion(L"1.0") == std::vector<int>({ 1, 0 }));
    CHECK(ParseVersion(L"v2.0.0-beta") == std::vector<int>({ 2, 0, 0 }));
    CHECK(ParseVersion(L"latest").empty());

    CHECK(Newer(L"v1.1.1", L"1.1.0"));
    CHECK(Newer(L"v1.10.0", L"1.9.9"));   // numbers, not text
    CHECK(Newer(L"2", L"1.9"));
    CHECK(!Newer(L"v1.1.0", L"1.1.0"));
    CHECK(!Newer(L"v1.1", L"1.1.0"));
    CHECK(!Newer(L"v1.0.9", L"1.1.0"));
    CHECK(!Newer(L"nightly", L"1.1.0"));

    const std::wstring json =
        L"{\"url\":\"https://api.github.com/repos/LankyFranky89/flickerless/releases/1\",\"tag_name\":\"v1.2.0\","
        L"\"draft\":false,\"prerelease\":false,\"assets\":["
        L"{\"name\":\"Flickerless.zip\",\"digest\":\"sha256:1111111111111111111111111111111111111111111111111111111111111111\","
        L"\"browser_download_url\":\"https://github.com/LankyFranky89/flickerless/releases/download/v1.2.0/Flickerless.zip\"},"
        L"{\"name\":\"Flickerless.exe\",\"digest\":\"sha256:ABCDEFabcdef0123456789abcdef0123456789abcdef0123456789abcdef0123\","
        L"\"browser_download_url\":\"https://github.com/LankyFranky89/flickerless/releases/download/v1.2.0/Flickerless.exe\"}]}";
    Release r;
    CHECK(ParseRelease(json, &r));
    CHECK(r.version == L"v1.2.0");
    CHECK(r.url == L"https://github.com/LankyFranky89/flickerless/releases/download/v1.2.0/Flickerless.exe");
    CHECK(r.sha256 == L"abcdefabcdef0123456789abcdef0123456789abcdef0123456789abcdef0123");
    CHECK(!r.draft && !r.prerelease);

    // older GitHub answers have no digest: still fine, without the check
    Release plain;
    CHECK(ParseRelease(L"{\"tag_name\":\"v1.3.0\",\"assets\":[{\"name\":\"Flickerless.exe\",\"browser_download_url\":"
                       L"\"https://github.com/LankyFranky89/flickerless/releases/download/v1.3.0/Flickerless.exe\"}]}",
                       &plain));
    CHECK(plain.sha256.empty());

    // no exe in the release, or one hosted elsewhere: nothing to install
    Release none;
    CHECK(!ParseRelease(L"{\"tag_name\":\"v1.3.0\",\"assets\":[]}", &none));
    CHECK(!ParseRelease(L"{\"tag_name\":\"v1.3.0\",\"assets\":[{\"browser_download_url\":\"https://evil.example/Flickerless.exe\"}]}", &none));
    CHECK(!ParseRelease(L"{\"message\":\"Not Found\"}", &none));

    Release pre;
    CHECK(ParseRelease(L"{\"tag_name\":\"v9.0.0\",\"prerelease\": true,\"assets\":[{\"browser_download_url\":"
                       L"\"https://github.com/LankyFranky89/flickerless/releases/download/v9.0.0/Flickerless.exe\"}]}",
                       &pre));
    CHECK(pre.prerelease);

    if (failures) {
        std::printf("%d update check(s) failed\n", failures);
        return 1;
    }
    std::printf("update tests passed\n");
    return 0;
}
