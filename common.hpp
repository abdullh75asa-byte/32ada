#pragma once
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <cstdint>
#include <string>
#include <vector>
#include <cstdio>

namespace fd {

    inline std::wstring ExeDir() {
        wchar_t buf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        std::wstring p = buf;
        auto s = p.find_last_of(L"\\/");
        return s == std::wstring::npos ? p : p.substr(0, s);
    }

    inline std::wstring SelfDir(HMODULE h) {
        wchar_t buf[MAX_PATH]{};
        GetModuleFileNameW(h, buf, MAX_PATH);
        std::wstring p = buf;
        auto s = p.find_last_of(L"\\/");
        return s == std::wstring::npos ? p : p.substr(0, s);
    }

    inline bool Valid(uintptr_t addr, size_t size) {
        if (!addr) return false;
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery((LPCVOID)addr, &mbi, sizeof mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        DWORD p = mbi.Protect & 0xFF;
        if (p == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD)) return false;
        auto end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        return addr + size <= end;
    }

    inline bool Read(uintptr_t addr, void* out, size_t size) {
        if (!Valid(addr, size)) return false;
        __try { memcpy(out, (const void*)addr, size); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        return true;
    }

    template <class T>
    inline bool ReadT(uintptr_t addr, T& out) { return Read(addr, &out, sizeof(T)); }

    inline uintptr_t ModuleBase(const wchar_t* name) {
        HMODULE mods[1024]; DWORD need = 0;
        if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return 0;
        for (DWORD i = 0; i < need / sizeof(HMODULE); ++i) {
            wchar_t path[MAX_PATH]{};
            if (GetModuleFileNameExW(GetCurrentProcess(), mods[i], path, MAX_PATH)) {
                std::wstring n = path;
                auto pos = n.find_last_of(L"\\/");
                if (pos != std::wstring::npos && _wcsicmp(n.c_str() + pos + 1, name) == 0)
                    return (uintptr_t)mods[i];
            }
        }
        return 0;
    }

    inline size_t ModuleSize(uintptr_t base) {
        if (!base) return 0;
        auto dos = (PIMAGE_DOS_HEADER)base;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
        auto nt = (PIMAGE_NT_HEADERS)(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
        return nt->OptionalHeader.SizeOfImage;
    }

    inline std::string Hex(uintptr_t v) {
        char b[32]; sprintf_s(b, "0x%llX", (unsigned long long)v); return b;
    }

    inline bool Pattern(const uint8_t* data, size_t size, const std::vector<int>& sig) {
        if (sig.size() > size) return false;
        for (size_t i = 0; i + sig.size() <= size; ++i) {
            bool ok = true;
            for (size_t j = 0; j < sig.size(); ++j) {
                if (sig[j] >= 0 && data[i + j] != (uint8_t)sig[j]) { ok = false; break; }
            }
            if (ok) return true;
        }
        return false;
    }

    inline std::vector<int> ParsePattern(const char* s) {
        std::vector<int> out; size_t i = 0;
        while (s[i]) {
            while (s[i] == ' ') ++i;
            if (!s[i]) break;
            if (s[i] == '?' || s[i] == '*') { out.push_back(-1); ++i; while (s[i] == '?' || s[i] == '*') ++i; }
            else { out.push_back((int)strtoul(std::string(s + i, 2).c_str(), nullptr, 16)); i += 2; }
        }
        return out;
    }

} // namespace fd