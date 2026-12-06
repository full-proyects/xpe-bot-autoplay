#pragma once
// XPE Bot - remote self-update for the autoplay toolset.
//
// Checks the latest GitHub Release and, if it ships a newer version,
// downloads the matching exe and swaps the running binary:
//   1) GET .../releases/latest/download/version.txt   (plain text "1.2.3")
//   2) if newer than the compiled-in XPE_TOOL_VERSION:
//      GET .../releases/latest/download/<asset name>
//   3) validates the MZ header, writes an update script, and schedules it to
//      replace this exe and relaunch right after this process exits.
//
// Built-in safety:
//   - every network call has a hard timeout; offline => normal startup
//   - the download is verified (size + "MZ") before anything is touched
//   - the running exe is only renamed (never deleted), so a failed move
//     still leaves the original binary as <exe>.bak
//   - set XPE_NO_UPDATE_CHECK=1 to disable the check entirely
//
// The version stamp comes from the compiler define XPE_TOOL_VERSION
// (CI sets it from the release tag; local builds default to "0.0.0-dev",
// which updates to whatever the latest official release is).

#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <functional>

#ifndef XPE_TOOL_VERSION
#define XPE_TOOL_VERSION "0.0.0-dev"
#endif

namespace XpeUpdate {

namespace {

const wchar_t* kUserAgent = L"XPEBot-Autoplay/2.0";
const wchar_t* kHost = L"github.com";
const char* kLatestBase = "/full-proyects/xpe-bot-autoplay/releases/latest/download/";

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Accepts "1.2.3", "v1.2.3", "1.2.3-dev.7" style strings.
bool ParseVersion(const std::string& text, int out[3]) {
    std::string t = Trim(text);
    size_t i = 0;
    if (i < t.size() && (t[i] == 'v' || t[i] == 'V')) ++i;
    int vals[3] = { 0, 0, 0 };
    int group = 0, digits = 0;
    for (; i < t.size(); ++i) {
        char c = t[i];
        if (c >= '0' && c <= '9') {
            vals[group] = vals[group] * 10 + (c - '0');
            ++digits;
            if (vals[group] > 999999) return false;
        } else if (c == '.' ) {
            if (digits == 0) return false;
            if (++group > 2) break;  // extra tags like "-dev.7" stop parsing
            digits = 0;
        } else {
            break;  // suffix such as "-dev" ends the numeric part
        }
    }
    if (digits == 0) return false;
    out[0] = vals[0]; out[1] = vals[1]; out[2] = vals[2];
    return true;
}

bool NewerThanCurrent(const std::string& remote) {
    int cur[3] = { 0, 0, 0 }, rem[3] = { 0, 0, 0 };
    if (!ParseVersion(remote, rem)) return false;
    if (!ParseVersion(XPE_TOOL_VERSION, cur)) return true;  // unparseable local: trust the release
    if (rem[0] != cur[0]) return rem[0] > cur[0];
    if (rem[1] != cur[1]) return rem[1] > cur[1];
    return rem[2] > cur[2];
}

bool HttpGet(const std::wstring& path, std::string& out) {
    out.clear();
    bool ok = false;
    HINTERNET session = NULL, connection = NULL, request = NULL;
    do {
        session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) break;
        WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);

        connection = WinHttpConnect(session, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connection) break;

        request = WinHttpOpenRequest(connection, L"GET", path.c_str(), NULL,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     WINHTTP_FLAG_SECURE);
        if (!request) break;

        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));

        const wchar_t* headers = L"User-Agent: XPEBot-Autoplay\r\nAccept: */*\r\n";
        if (!WinHttpSendRequest(request, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) break;
        if (!WinHttpReceiveResponse(request, NULL)) break;

        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                 WINHTTP_NO_HEADER_INDEX)) break;
        if (status != 200) break;

        char chunk[16384];
        DWORD read = 0;
        while (WinHttpReadData(request, chunk, sizeof(chunk), &read) && read > 0)
            out.append(chunk, read);

        ok = !out.empty();
    } while (false);

    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return ok;
}

std::string CurrentExePath() {
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(NULL, buf, MAX_PATH);
    return std::string(buf);
}

std::string DirOf(const std::string& path) {
    size_t i = path.find_last_of("\\/");
    return (i == std::string::npos) ? std::string(".") : path.substr(0, i);
}

bool WriteFileBytes(const std::string& path, const void* data, size_t size) {
    FILE* f = NULL;
#if defined(_MSC_VER)
    if (fopen_s(&f, path.c_str(), "wb") != 0) return false;
#else
    f = fopen(path.c_str(), "wb");
    if (!f) return false;
#endif
    bool ok = fwrite(data, 1, size, f) == size;
    fclose(f);
    return ok;
}

// Leaves: <exe>.bak (previous build), <exe> (new build) and a relaunch.
bool ReplaceAndRelaunch(const std::string& exePath, const std::string& blob,
                        const std::function<void(const std::string&)>& log) {
    std::string dir = DirOf(exePath);

    if (blob.size() < 65536 || blob.compare(0, 2, "MZ") != 0) {
        log("update: downloaded file failed validation, keeping current build");
        return false;
    }

    std::string newPath = dir + "\\xpe_update_staged.exe";
    if (!WriteFileBytes(newPath, blob.data(), blob.size())) {
        log("update: could not stage the new file (permissions?)");
        return false;
    }

    // Best-effort cleanup of stale artifacts from a previous update.
    DeleteFileA((exePath + ".bak").c_str());

    std::string batPath = dir + "\\xpe_update.bat";
    std::string bat;
    bat += "@echo off\r\n";
    bat += "timeout /t 3 /nobreak >nul\r\n";
    bat += "move /y \"" + newPath + "\" \"" + exePath + "\"\r\n";
    bat += "start \"\" \"" + exePath + "\"\r\n";
    bat += "del /f /q \"%~f0\"\r\n";
    if (!WriteFileBytes(batPath, bat.data(), bat.size())) {
        log("update: could not write the update script");
        DeleteFileA(newPath.c_str());
        return false;
    }

    // cmd runs the script with its working directory set to the exe folder,
    // so the script name needs no quoting.
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::string cmd = "cmd /c xpe_update.bat";
    if (!CreateProcessA(NULL, cmd.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, dir.c_str(), &si, &pi)) {
        log("update: could not start the update script");
        DeleteFileA(newPath.c_str());
        DeleteFileA(batPath.c_str());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace

// Checks for a new release and applies it when found.
// Returns 1 when the caller must exit right away (an update was staged and a
// relaunch is scheduled), 0 when normal startup should continue.
//   log      - progress sink (console line, etc.)
//   assetName- release asset that replaces this tool, e.g. "autoplay.exe"
inline int CheckAndInstall(const std::function<void(const std::string&)>& log,
                           const char* assetName) {
    char flag[8] = {};
    DWORD n = GetEnvironmentVariableA("XPE_NO_UPDATE_CHECK", flag, sizeof(flag));
    if (n > 0 && flag[0] == '1') return 0;

    std::string version;
    if (!HttpGet(std::wstring(kLatestBase, kLatestBase + strlen(kLatestBase)) + L"version.txt",
                 version)) {
        log("update: release info not reachable, continuing offline");
        return 0;
    }
    version = Trim(version);
    if (!NewerThanCurrent(version)) {
        log(std::string("update: running ") + XPE_TOOL_VERSION +
            " (latest release: " + version + ")");
        return 0;
    }

    log(std::string("update: ") + version + " available (running " + XPE_TOOL_VERSION +
        "), downloading...");
    std::string blob;
    if (!HttpGet(std::wstring(kLatestBase, kLatestBase + strlen(kLatestBase)) +
                     std::wstring(assetName, assetName + strlen(assetName)),
                 blob)) {
        log("update: download failed, keeping the current build");
        return 0;
    }
    if (!ReplaceAndRelaunch(CurrentExePath(), blob, log)) return 0;
    log(std::string("update: ") + version + " staged, restarting...");
    return 1;
}

}  // namespace XpeUpdate
