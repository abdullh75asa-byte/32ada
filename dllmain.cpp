#include "../shared/common.hpp"
#include "hook.hpp"
#include "scanner.hpp"

static HMODULE g_self = nullptr;

static DWORD WINAPI Main(LPVOID) {
    // ننتظر الموديولات والجهاز الرسومي
    for (int i = 0; i < 200; ++i) {
        if (fd::ModuleBase(L"citizen-game-main.dll") && fd::ModuleBase(L"d3d11.dll")) break;
        Sleep(150);
    }
    scan::Reload();
    for (int i = 0; i < 100; ++i) {
        if (fd::hook::Install()) return 0;
        Sleep(250);
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        CreateThread(nullptr, 0, Main, nullptr, 0, nullptr);
    }
    return TRUE;
}