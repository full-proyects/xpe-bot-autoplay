#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <iostream>
#include <string>
#include <TlHelp32.h>
#include <vector>
#include <cstdint>
#include <cstring>

// Brawlhalla uses the Apollo/AIR runtime. Its top-level window does not
// resolve through FindWindowA(NULL, title) on every system, while the
// class+title search does. Fall back to process-name enumeration so the
// hook still attaches when the title changes or is localized.
static std::string to_utf8_string(const wchar_t* value) {
    if (!value) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed) - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

static HWND FindGameWindow(const char* windowName) {
    HWND hwnd = FindWindowA("ApolloRuntimeContentWindow", windowName);
    if (hwnd) return hwnd;
    hwnd = FindWindowA(nullptr, windowName);
    if (hwnd) return hwnd;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return nullptr;
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            const std::string exe = to_utf8_string(pe.szExeFile);
            if (_stricmp(exe.c_str(), "Brawlhalla.exe") == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!pid) return nullptr;

    struct WindowByPid {
        DWORD pid;
        HWND hwnd;
    } ctx{pid, nullptr};
    EnumWindows(+[](HWND handle, LPARAM param) -> BOOL {
        auto* c = reinterpret_cast<WindowByPid*>(param);
        DWORD owner = 0;
        GetWindowThreadProcessId(handle, &owner);
        if (owner == c->pid && IsWindowVisible(handle)) {
            c->hwnd = handle;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.hwnd;
}

// Minimal Win32 process-memory helper used by the diagnostic tools and bot.
class Memory {
public:
    HANDLE hproccess = NULL;
    DWORD pID = NULL;

    ~Memory() {
        if (hproccess) CloseHandle(hproccess);
    }

    bool init(const char* windowName, HWND& out) {
        HWND hwnd = FindGameWindow(windowName);
        if (!hwnd) return false;
        out = hwnd;
        GetWindowThreadProcessId(hwnd, &pID);
        if (!pID) return false;
        hproccess = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pID);
        return hproccess != NULL;
    }

    uintptr_t GetModuleBaseAddress(const char* modName) {
        uintptr_t base = 0;
        HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pID);
        if (hSnap == INVALID_HANDLE_VALUE) return 0;

        MODULEENTRY32W me;
        me.dwSize = sizeof(me);
        if (Module32FirstW(hSnap, &me)) {
            do {
                char name[256];
                WideCharToMultiByte(CP_ACP, 0, me.szModule, -1, name, sizeof(name), nullptr, nullptr);
                if (_stricmp(name, modName) == 0) {
                    base = (uintptr_t)me.modBaseAddr;
                    break;
                }
            } while (Module32NextW(hSnap, &me));
        }
        CloseHandle(hSnap);
        return base;
    }

    uintptr_t find_pattern_safe(const char* pattern, const char* mask) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        uintptr_t cur = (uintptr_t)si.lpMinimumApplicationAddress;
        uintptr_t max = (uintptr_t)si.lpMaximumApplicationAddress;
        size_t len = strlen(mask);

        MEMORY_BASIC_INFORMATION mbi;
        std::vector<uint8_t> buf;

        while (cur < max) {
            SIZE_T queried = VirtualQueryEx(hproccess, (LPCVOID)cur, &mbi, sizeof(mbi));
            if (!queried || mbi.RegionSize == 0) break;

            DWORD protection = mbi.Protect & 0xFF;
            bool executable = protection == PAGE_EXECUTE ||
                              protection == PAGE_EXECUTE_READ ||
                              protection == PAGE_EXECUTE_READWRITE ||
                              protection == PAGE_EXECUTE_WRITECOPY;
            if (mbi.State == MEM_COMMIT && executable &&
                !(mbi.Protect & PAGE_GUARD) && mbi.RegionSize >= len) {
                buf.resize(mbi.RegionSize);
                if (ReadProcessMemory(hproccess, mbi.BaseAddress, buf.data(), mbi.RegionSize, nullptr)) {
                    for (size_t i = 0; i <= mbi.RegionSize - len; i++) {
                        bool found = true;
                        for (size_t j = 0; j < len; j++) {
                            if (mask[j] == 'x' && buf[i+j] != (uint8_t)pattern[j]) {
                                found = false; break;
                            }
                        }
                        if (found) return (uintptr_t)mbi.BaseAddress + i;
                    }
                }
            }
            uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            if (next <= cur) break;
            cur = next;
        }
        return 0;
    }

    uintptr_t allocate_memory_near(uintptr_t target, size_t size) {
        for (uintptr_t i = target - 0x70000000; i < target + 0x70000000; i += 0x10000) {
            uintptr_t addr = (uintptr_t)VirtualAllocEx(hproccess, (LPVOID)i, size,
                MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (addr) return addr;
        }
        return 0;
    }

    bool write_bytes(uintptr_t address, const std::vector<uint8_t>& bytes) {
        SIZE_T written = 0;
        bool ok = WriteProcessMemory(hproccess, (LPVOID)address, bytes.data(), bytes.size(), &written) != FALSE &&
                  written == bytes.size();
        if (ok) FlushInstructionCache(hproccess, (LPCVOID)address, bytes.size());
        return ok;
    }

    template<typename T>
    T read(uintptr_t address) {
        T buf{};
        try_read(address, buf);
        return buf;
    }

    template<typename T>
    bool try_read(uintptr_t address, T& out) {
        out = T{};
        SIZE_T bytesRead = 0;
        return address != 0 &&
               ReadProcessMemory(hproccess, (LPCVOID)address, &out, sizeof(T), &bytesRead) != FALSE &&
               bytesRead == sizeof(T);
    }

    template<typename T>
    void write(uintptr_t address, T value) {
        WriteProcessMemory(hproccess, (LPVOID)address, &value, sizeof(T), NULL);
    }
};

