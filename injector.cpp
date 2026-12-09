#include "injector.hpp"
#include "resource.h"
#include <set>

namespace fd::inj {

    static std::set<DWORD> GameWindows() {
        std::set<DWORD> out;
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            wchar_t cls[64]{};
            GetClassNameW(h, cls, 64);
            if (_wcsicmp(cls, L"grcWindow") == 0 || _wcsicmp(cls, L"CitizenFX") == 0) {
                DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
                if (pid) ((std::set<DWORD>*)lp)->insert(pid);
            }
            return TRUE;
            }, (LPARAM)&out);
        return out;
    }

    std::vector<Target> List(bool all) {
        std::vector<Target> out;
        auto wins = GameWindows();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return out;
        PROCESSENTRY32W pe{ sizeof pe };
        if (Process32FirstW(snap, &pe)) do {
            std::wstring n = pe.szExeFile;
            bool game = n.find(L"GTAProcess") != std::wstring::npos ||
                n.find(L"FiveM") != std::wstring::npos;
            if (!all && !game) continue;
            Target t{}; t.pid = pe.th32ProcessID; t.exe = n;
            t.hasWindow = wins.count(t.pid) > 0;

            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, t.pid);
            if (h) {
                wchar_t p[MAX_PATH]{}; DWORD sz = MAX_PATH;
                if (QueryFullProcessImageNameW(h, 0, p, &sz)) t.path = p;
                CloseHandle(h);
            }
            HANDLE mods = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, t.pid);
            if (mods != INVALID_HANDLE_VALUE) {
                MODULEENTRY32W me{ sizeof me };
                if (Module32FirstW(mods, &me)) do {
                    if (_wcsicmp(me.szModule, L"dumper.dll") == 0) { t.loaded = true; break; }
                } while (Module32NextW(mods, &me));
                CloseHandle(mods);
            }
            out.push_back(std::move(t));
        } while (Process32NextW(snap, &pe));
        CloseHandle(snap);
        return out;
    }

    bool Inject(DWORD pid, const std::wstring& dll, std::string& err) {
        HANDLE p = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!p) { err = "OpenProcess failed"; return false; }

        SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
        void* remote = VirtualAllocEx(p, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remote) { err = "VirtualAllocEx failed"; CloseHandle(p); return false; }
        if (!WriteProcessMemory(p, remote, dll.c_str(), bytes, nullptr)) {
            err = "WriteProcessMemory failed"; VirtualFreeEx(p, remote, 0, MEM_RELEASE); CloseHandle(p); return false;
        }

        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        auto load = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
        HANDLE th = CreateRemoteThread(p, nullptr, 0, load, remote, 0, nullptr);
        if (!th) { err = "CreateRemoteThread failed"; VirtualFreeEx(p, remote, 0, MEM_RELEASE); CloseHandle(p); return false; }

        WaitForSingleObject(th, 10000);
        DWORD code = 0; GetExitCodeThread(th, &code);
        CloseHandle(th);
        VirtualFreeEx(p, remote, 0, MEM_RELEASE);
        CloseHandle(p);
        if (code == 0) { err = "LoadLibraryW returned null (check build/x64)"; return false; }
        return true;
    }

    bool Eject(DWORD pid, std::string& err) {
        HANDLE p = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!p) { err = "OpenProcess failed"; return false; }

        uintptr_t remoteBase = 0;
        HANDLE mods = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (mods == INVALID_HANDLE_VALUE) { err = "snapshot failed"; CloseHandle(p); return false; }
        MODULEENTRY32W me{ sizeof me };
        if (Module32FirstW(mods, &me)) do {
            if (_wcsicmp(me.szModule, L"dumper.dll") == 0) { remoteBase = (uintptr_t)me.modBaseAddr; break; }
        } while (Module32NextW(mods, &me));
        CloseHandle(mods);
        if (!remoteBase) { err = "dumper.dll not loaded"; CloseHandle(p); return false; }

        // FreeLibrary في العملية الهدف = kernel32(remote) + دلتا محلية
        uintptr_t localK32 = (uintptr_t)GetModuleHandleW(L"kernel32.dll");
        uintptr_t localFree = (uintptr_t)GetProcAddress((HMODULE)localK32, "FreeLibrary");
        uintptr_t remoteK32 = 0;
        mods = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (mods != INVALID_HANDLE_VALUE) {
            if (Module32FirstW(mods, &me)) do {
                if (_wcsicmp(me.szModule, L"kernel32.dll") == 0) { remoteK32 = (uintptr_t)me.modBaseAddr; break; }
            } while (Module32NextW(mods, &me));
            CloseHandle(mods);
        }
        if (!remoteK32) { err = "kernel32 not found remotely"; CloseHandle(p); return false; }

        auto remoteFree = (LPTHREAD_START_ROUTINE)(remoteK32 + (localFree - localK32));
        HANDLE th = CreateRemoteThread(p, nullptr, 0, remoteFree, (void*)remoteBase, 0, nullptr);
        if (!th) { err = "CreateRemoteThread failed"; CloseHandle(p); return false; }
        WaitForSingleObject(th, 10000);
        CloseHandle(th); CloseHandle(p);
        return true;
    }

    bool ExtractSelfDll(std::wstring& outPath, std::string& err) {
        HMODULE self = GetModuleHandleW(nullptr);
        HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(IDR_DUMPER), RT_RCDATA);
        if (!res) { err = "embedded dumper.dll missing"; return false; }
        DWORD size = SizeofResource(self, res);
        void* data = LockResource(LoadResource(self, res));
        if (!data || !size) { err = "resource lock failed"; return false; }

        wchar_t tmp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp);
        outPath = std::wstring(tmp) + L"fivem_dumper_" + std::to_wstring(GetCurrentProcessId()) + L".dll";
        HANDLE f = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) { err = "temp write failed"; return false; }
        DWORD w = 0;
        WriteFile(f, data, size, &w, nullptr);
        CloseHandle(f);
        return w == size;
    }

} // namespace fd::inj