// Flickerless: the updater (see update.h).
#include "update.h"
#include "util.h"

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <cstdio>
#include <string>
#include <vector>

namespace update {
namespace {

#ifdef FLICKERLESS_TEST
std::wstring Env(const wchar_t* name) {
    wchar_t value[MAX_PATH] = L"";
    return GetEnvironmentVariableW(name, value, MAX_PATH) ? value : L"";
}
#endif

// GET over HTTPS, following redirects (GitHub's downloads redirect to its file host).
// At most `limit` bytes. False on any error or a status other than 200.
bool HttpGet(const std::wstring& url, std::string* body, size_t limit, std::wstring* error, DWORD* answered = nullptr) {
    URL_COMPONENTSW parts = {};
    parts.dwStructSize = sizeof parts;
    wchar_t host[256] = L"", path[2048] = L"";
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
        *error = L"not an https address";
        return false;
    }
    std::wstring agent = std::wstring(L"Flickerless/") + kVersion;
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { *error = L"WinHTTP could not start"; return false; }
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    HINTERNET connect = WinHttpConnect(session, host, parts.nPort, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     WINHTTP_FLAG_SECURE)
                                : nullptr;
    bool ok = false;
    if (request) {
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof redirects);
        const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
        if (WinHttpSendRequest(request, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, size = sizeof status;
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                WINHTTP_NO_HEADER_INDEX);
            if (answered) *answered = status;
            if (status == 200) {
                ok = true;
                body->clear();
                for (;;) {
                    DWORD available = 0;
                    if (!WinHttpQueryDataAvailable(request, &available)) { ok = false; *error = L"the download broke off"; break; }
                    if (!available) break;
                    if (body->size() + available > limit) { ok = false; *error = L"the answer is too big"; break; }
                    size_t at = body->size();
                    body->resize(at + available);
                    DWORD read = 0;
                    if (!WinHttpReadData(request, &(*body)[at], available, &read)) { ok = false; *error = L"the download broke off"; break; }
                    body->resize(at + read);
                }
            } else {
                *error = L"GitHub answered " + std::to_wstring(status) + (status == 404 ? L" (no release yet, or the repository is private)" : L"");
            }
        } else {
            *error = L"no connection to GitHub (error " + std::to_wstring(GetLastError()) + L")";
        }
    } else {
        *error = L"no connection to GitHub";
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return ok;
}

bool ReadFileBytes(const std::wstring& path, std::string* bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart < (64 << 20);
    if (ok) {
        bytes->resize((size_t)size.QuadPart);
        DWORD read = 0;
        ok = bytes->empty() || (ReadFile(file, &(*bytes)[0], (DWORD)bytes->size(), &read, nullptr) && read == bytes->size());
    }
    CloseHandle(file);
    return ok;
}

bool WriteFileBytes(const std::wstring& path, const std::string& bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written, nullptr) && written == bytes.size();
    ok = FlushFileBuffers(file) && ok;
    CloseHandle(file);
    return ok;
}

std::wstring Sha256Hex(const std::string& bytes) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32];
    std::wstring hex;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
        BCryptHashData(hash, (PUCHAR)bytes.data(), (ULONG)bytes.size(), 0) == 0 && BCryptFinishHash(hash, digest, 32, 0) == 0) {
        wchar_t two[3];
        for (unsigned char b : digest) {
            swprintf(two, 3, L"%02x", b);
            hex += two;
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    return hex;
}

// A 64-bit Windows program: "MZ", then a PE header for x64.
bool LooksLikeOurExe(const std::string& bytes) {
    if (bytes.size() < 100 * 1024 || bytes[0] != 'M' || bytes[1] != 'Z') return false;
    unsigned pe = (unsigned char)bytes[0x3C] | ((unsigned char)bytes[0x3D] << 8) | ((unsigned char)bytes[0x3E] << 16);
    if (pe + 6 > bytes.size()) return false;
    return bytes.compare(pe, 4, std::string("PE\0\0", 4)) == 0 && (unsigned char)bytes[pe + 4] == 0x64 && (unsigned char)bytes[pe + 5] == 0x86;
}

struct InstallJob {
    HWND notify;
    Release release;
};

void Done(HWND notify, bool started, const std::wstring& message) {
    Log(L"update: %ls", message.c_str());
    auto* text = new std::wstring(message);
    if (!PostMessageW(notify, WM_UPDATE_INSTALLED, started ? 1 : 0, (LPARAM)text)) delete text;
}

// The end-to-end test's stand-ins for the network; only the test build reads them.
static std::wstring TestSwitch(const wchar_t* name) {
#ifdef FLICKERLESS_TEST
    return Env(name);
#else
    (void)name;
    return L"";
#endif
}

DWORD WINAPI CheckThread(LPVOID parameter) {
    HWND notify = (HWND)parameter;
    std::string body;
    DWORD status = 0;
    CheckResult result = CheckResult::NoAnswer;
    std::wstring error, fake = TestSwitch(L"FLICKERLESS_TEST_RELEASE");
    bool ok = fake.empty() ? HttpGet(std::wstring(L"https://api.github.com/repos/") + kRepo + L"/releases/latest", &body, 1 << 20, &error, &status)
                           : ReadFileBytes(fake, &body);
    if (fake == L"none") status = 404;
    Release* release = nullptr;
    if (ok) {
        int length = MultiByteToWideChar(CP_UTF8, 0, body.data(), (int)body.size(), nullptr, 0);
        std::wstring json(length, L'\0');
        if (length) MultiByteToWideChar(CP_UTF8, 0, body.data(), (int)body.size(), &json[0], length);
        release = new Release();
        if (!ParseRelease(json, release) || release->draft || release->prerelease) {
            Log(L"update: the latest release has no Flickerless.exe to install");
            delete release;
            release = nullptr;
            result = CheckResult::NoRelease;
        } else {
            result = CheckResult::Found;
            Log(L"update: latest release %ls, this is %ls%ls", release->version.c_str(), kVersion,
                Newer(release->version, kVersion) ? L": newer" : L"");
        }
    } else {
        if (status == 404) result = CheckResult::NoRelease;
        Log(L"update: could not check: %ls", error.c_str());
    }
    if (!PostMessageW(notify, WM_UPDATE_CHECKED, (WPARAM)result, (LPARAM)release)) delete release;
    return 0;
}

DWORD WINAPI InstallThread(LPVOID parameter) {
    InstallJob job = *(InstallJob*)parameter;
    delete (InstallJob*)parameter;
    std::string bytes;
    std::wstring error, fake = TestSwitch(L"FLICKERLESS_TEST_DOWNLOAD");
    Log(L"update: downloading %ls", fake.empty() ? job.release.url.c_str() : fake.c_str());
    bool ok = fake.empty() ? HttpGet(job.release.url, &bytes, 64 << 20, &error) : ReadFileBytes(fake, &bytes);
    if (!ok) { Done(job.notify, false, L"the download failed: " + error); return 0; }
    if (!LooksLikeOurExe(bytes)) { Done(job.notify, false, L"the download is not a 64-bit Windows program; nothing was changed"); return 0; }
    if (!job.release.sha256.empty()) {
        std::wstring got = Sha256Hex(bytes);
        if (got != job.release.sha256) {
            Done(job.notify, false, L"the download does not match GitHub's checksum (" + got + L"); nothing was changed");
            return 0;
        }
        Log(L"update: checksum matches, sha256 %ls", got.c_str());
    }

    // The running exe can be renamed but not overwritten: new file next to it, then swap.
    std::wstring self = ExePath();
    std::wstring folder = self.substr(0, self.find_last_of(L'\\') + 1);
    std::wstring fresh = folder + L"Flickerless.new.exe", old = folder + L"Flickerless.old.exe";
    if (!WriteFileBytes(fresh, bytes)) {
        DeleteFileW(fresh.c_str());
        Done(job.notify, false, L"could not write next to " + self + L" (is the folder write-protected?); nothing was changed");
        return 0;
    }
    DeleteFileW(old.c_str());
    if (!MoveFileExW(self.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(fresh.c_str());
        Done(job.notify, false, L"could not move the running exe aside (error " + std::to_wstring(GetLastError()) + L"); nothing was changed");
        return 0;
    }
    if (!MoveFileExW(fresh.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DWORD code = GetLastError();
        MoveFileExW(old.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING);   // put it back
        DeleteFileW(fresh.c_str());
        Done(job.notify, false, L"could not put the new exe in place (error " + std::to_wstring(code) + L"); the old one is back");
        return 0;
    }
    // start the new one; it waits for this one to exit before it takes over
    wchar_t commandLine[MAX_PATH * 3];
    swprintf(commandLine, MAX_PATH * 3, L"\"%ls\" --after-update %lu", self.c_str(), GetCurrentProcessId());
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(self.c_str(), commandLine, nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &si, &pi)) {
        DWORD code = GetLastError();
        MoveFileExW(self.c_str(), fresh.c_str(), MOVEFILE_REPLACE_EXISTING);   // undo: old one back in place
        MoveFileExW(old.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING);
        DeleteFileW(fresh.c_str());
        Done(job.notify, false, L"the new version did not start (error " + std::to_wstring(code) + L"); the old one is back");
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Done(job.notify, true, L"installed " + job.release.version + L", starting it");
    return 0;
}

}  // namespace

void Check(HWND notify) {
    HANDLE thread = CreateThread(nullptr, 0, CheckThread, notify, 0, nullptr);
    if (thread) CloseHandle(thread);
}

void Install(HWND notify, const Release& release) {
    auto* job = new InstallJob{ notify, release };
    HANDLE thread = CreateThread(nullptr, 0, InstallThread, job, 0, nullptr);
    if (thread) CloseHandle(thread);
    else delete job;
}

void FinishUpdate(const wchar_t* commandLine) {
    const wchar_t* flag = wcsstr(commandLine, L"--after-update ");
    if (!flag) return;
    DWORD pid = (DWORD)wcstoul(flag + 15, nullptr, 10);
    HANDLE old = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (old) {
        WaitForSingleObject(old, 15000);
        CloseHandle(old);
    }
    std::wstring self = ExePath();
    std::wstring previous = self.substr(0, self.find_last_of(L'\\') + 1) + L"Flickerless.old.exe";
    for (int i = 0; i < 20 && GetFileAttributesW(previous.c_str()) != INVALID_FILE_ATTRIBUTES; i++) {
        if (DeleteFileW(previous.c_str())) break;
        Sleep(250);
    }
    Log(L"update: now running %ls", kVersion);
}

}  // namespace update
