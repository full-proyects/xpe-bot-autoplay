// xpe_aobscan — XPE Bot offset re-discovery scanner
// Copyright (c) 2026 xpe.nett. MIT License.
//
// Read-only scanner. Finds the position-read instruction family
// (movsd xmm1, [reg+disp32] -> F2 0F 10 /r with mod=10, reg=xmm1) inside the
// Adobe AIR.dll module of a running Brawlhalla process, and reports:
//   1. Exact hits of the legacy AOB  F2 0F 10 8B 40 01 00 00
//   2. disp32 histogram of the instruction family (candidate position offsets)
//   3. (x, y) candidates: hits within 64 bytes whose disps differ by exactly 8
//
// Usage:
//   xpe_aobscan.exe                 -> finds Brawlhalla.exe automatically
//   xpe_aobscan.exe --pid 1234      -> attach to a specific PID
//   xpe_aobscan.exe --file PATH     -> scan a raw file (offline testing)
//
// Output: console + xpe_aobscan_report.txt next to the executable.

#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

struct Hit {
    uint64_t rva;
    uint8_t modrm;
    int32_t disp;
};

const uint8_t kLegacyAob[] = { 0xF2, 0x0F, 0x10, 0x8B, 0x40, 0x01, 0x00, 0x00 };

// movsd xmm1,[reg+disp32]: modrm = mod<<6 | reg<<3 | rm = 0x80 | (1<<3) | rm = 0x88 | rm.
// rm=4 requires SIB (skip). Legacy AOB uses 0x8B (rbx).
bool IsFamilyModrm(uint8_t m) {
    if ((m & 0xF8) != 0x88) return false;
    return (m & 0x07) != 0x04;
}

std::ofstream g_report;

void Log(const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    fprintf(stderr, "%s\n", buf);
    if (g_report.is_open()) g_report << buf << "\n";
}

bool ReadAllFile(const char* path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !out.empty();
}

struct ModuleInfo { uint64_t base = 0; uint64_t size = 0; std::string name; };

bool FindAirModuleInProcess(HANDLE proc, ModuleInfo& air) {
    HMODULE mods[1024]; DWORD needed = 0;
    if (!EnumProcessModules(proc, mods, sizeof(mods), &needed)) return false;
    int count = (int)(needed / sizeof(HMODULE));
    if (count > 1024) count = 1024;
    for (int i = 0; i < count; ++i) {
        char name[MAX_PATH]{};
        if (GetModuleFileNameExA(proc, mods[i], name, MAX_PATH)) {
            std::string lower = name;
            for (auto& c : lower) c = (char)tolower((unsigned char)c);
            if (lower.find("adobe air.dll") != std::string::npos) {
                MODULEINFO mi{};
                if (GetModuleInformation(proc, mods[i], &mi, sizeof(mi))) {
                    air.base = (uint64_t)mi.lpBaseOfDll;
                    air.size = mi.SizeOfImage;
                    air.name = name;
                    return true;
                }
            }
        }
    }
    return false;
}

void ScanBuffer(const uint8_t* data, uint64_t size, const char* label) {
    std::vector<Hit> family;
    std::vector<uint64_t> legacy;
    for (uint64_t i = 0; i + 8 <= size; ++i) {
        if (data[i] == 0xF2 && data[i + 1] == 0x0F && data[i + 2] == 0x10 && IsFamilyModrm(data[i + 3])) {
            Hit h;
            h.rva = i;
            h.modrm = data[i + 3];
            memcpy(&h.disp, data + i + 4, 4);
            if (h.disp >= 0x40 && h.disp <= 0x1000) family.push_back(h);
            if (memcmp(data + i, kLegacyAob, sizeof(kLegacyAob)) == 0) legacy.push_back(i);
        }
    }
    Log("[=] %s: %llu family hits, %llu legacy-exact hits", label,
        (unsigned long long)family.size(), (unsigned long long)legacy.size());
    for (uint64_t r : legacy) Log("[LEGACY] RVA 0x%llX (legacy pattern intact)", (unsigned long long)r);

    std::map<int32_t, int> hist;
    for (const Hit& h : family) hist[h.disp]++;
    Log("[=] disp histogram (top 20):");
    std::vector<std::pair<int32_t, int>> ranked(hist.begin(), hist.end());
    std::sort(ranked.begin(), ranked.end(), [](const std::pair<int32_t, int>& a, const std::pair<int32_t, int>& b) {
        return a.second > b.second;
    });
    for (size_t i = 0; i < ranked.size() && i < 20; ++i)
        Log("    disp 0x%04X : %d hits", (unsigned)ranked[i].first, ranked[i].second);

    Log("[=] xy-pair candidates (disp1 - disp2 == 8, within 64 bytes):");
    int pairs = 0;
    for (size_t i = 0; i < family.size() && pairs < 40; ++i) {
        for (size_t j = i + 1; j < family.size() && pairs < 40; ++j) {
            if (family[j].rva > family[i].rva + 64) break;
            if (family[i].disp - family[j].disp == 8) {
                Log("    RVA 0x%llX (x=0x%X, modrm %02X) + RVA 0x%llX (y=0x%X, modrm %02X)",
                    (unsigned long long)family[i].rva, (unsigned)family[i].disp, (unsigned)family[i].modrm,
                    (unsigned long long)family[j].rva, (unsigned)family[j].disp, (unsigned)family[j].modrm);
                ++pairs;
            }
        }
    }
    if (pairs == 0) Log("    (none — the position-read pair moved or changed encoding)");
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);

    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    std::string reportPath = exePath;
    size_t slash = reportPath.find_last_of("\\/");
    if (slash != std::string::npos) reportPath = reportPath.substr(0, slash);
    reportPath += "\\xpe_aobscan_report.txt";
    g_report.open(reportPath, std::ios::out | std::ios::trunc);

    if (argc >= 3 && strcmp(argv[1], "--file") == 0) {
        std::vector<uint8_t> data;
        if (!ReadAllFile(argv[2], data)) { Log("[!] could not read %s", argv[2]); return 1; }
        Log("[=] file mode: %s (%llu bytes)", argv[2], (unsigned long long)data.size());
        ScanBuffer(data.data(), data.size(), argv[2]);
        Log("[=] report: %s", reportPath.c_str());
        return 0;
    }

    DWORD pid = 0;
    ModuleInfo air;
    if (argc >= 3 && strcmp(argv[1], "--pid") == 0) {
        pid = (DWORD)atoi(argv[2]);
        HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!proc) { Log("[!] OpenProcess(%lu) failed", pid); return 1; }
        bool ok = FindAirModuleInProcess(proc, air);
        CloseHandle(proc);
        if (!ok) { Log("[!] Adobe AIR.dll not loaded in PID %lu", pid); return 2; }
    } else {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) { Log("[!] snapshot failed"); return 1; }
        PROCESSENTRY32 pe{}; pe.dwSize = sizeof(pe);
        bool found = false;
        if (Process32First(snap, &pe)) {
            do {
                if (_stricmp(pe.szExeFile, "Brawlhalla.exe") == 0) { pid = pe.th32ProcessID; found = true; break; }
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
        if (!found) {
            Log("[!] Brawlhalla.exe not running. Open the game (Training/local match) and retry.");
            Log("[=] report: %s", reportPath.c_str());
            return 2;
        }
        HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!proc) { Log("[!] OpenProcess(%lu) failed", pid); return 1; }
        bool ok = FindAirModuleInProcess(proc, air);
        CloseHandle(proc);
        if (!ok) { Log("[!] Adobe AIR.dll not found in Brawlhalla process"); return 2; }
    }

    Log("[+] PID %lu | %s base=0x%llX size=0x%llX", pid, air.name.c_str(),
        (unsigned long long)air.base, (unsigned long long)air.size);

    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!proc) { Log("[!] OpenProcess failed"); return 1; }
    std::vector<uint8_t> data(air.size);
    SIZE_T got = 0;
    BOOL ok = ReadProcessMemory(proc, (LPCVOID)(uintptr_t)air.base, data.data(), (SIZE_T)air.size, &got);
    CloseHandle(proc);
    if (!ok || got == 0) { Log("[!] ReadProcessMemory failed or empty"); return 1; }
    Log("[=] read %llu / %llu bytes", (unsigned long long)got, (unsigned long long)air.size);

    ScanBuffer(data.data(), got, "Adobe AIR.dll");
    Log("[=] report: %s", reportPath.c_str());
    return 0;
}
