// ============================================================================
//  FiveMDumper - single source file
//  يتبنى مرتين:
//    -D FD_LOADER  -> loader.exe (WIN32) مع dumper.dll مدمج كريسورس
//    بدون تعريف    -> dumper.dll (SHARED)
// ============================================================================
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <mutex>
#include <exception>

#ifdef FD_LOADER
#include <deque>
#include <set>
#include <shellapi.h>
#include "resource.h"
#pragma comment(lib, "shell32.lib")
#ifndef IDR_DUMPER
#define IDR_DUMPER 101
#endif
#else
#include <minhook.h>
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// ============================================================================
//  مشترك
// ============================================================================
namespace fd {

    inline std::wstring ExeDir() {
        wchar_t b[MAX_PATH]{}; GetModuleFileNameW(nullptr, b, MAX_PATH);
        std::wstring p = b; auto s = p.find_last_of(L"\\/");
        return s == std::wstring::npos ? p : p.substr(0, s);
    }
    inline std::wstring SelfDir(HMODULE h) {
        wchar_t b[MAX_PATH]{}; GetModuleFileNameW(h, b, MAX_PATH);
        std::wstring p = b; auto s = p.find_last_of(L"\\/");
        return s == std::wstring::npos ? p : p.substr(0, s);
    }
    inline std::wstring Widen(const char* s) {
        if (!s || !*s) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
        std::wstring o(n ? n - 1 : 0, L'\0');
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, o.data(), n);
        return o;
    }
    inline std::string Narrow(const std::wstring& s) {
        if (s.empty()) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string o(n, '\0');
        if (n) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), o.data(), n, nullptr, nullptr);
        return o;
    }

    // لوج ملف - يشتغل حتى لو الواجهة ما ظهرت
    inline void LogFile(const char* fmt, ...) {
        wchar_t t[MAX_PATH]{}; GetTempPathW(MAX_PATH, t);
        std::wstring p = std::wstring(t) + L"fivem_dumper.log";
        FILE* f = nullptr;
        if (_wfopen_s(&f, p.c_str(), L"a") != 0 || !f) return;
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
        va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
        fputc('\n', f); fclose(f);
    }

    inline bool Valid(uintptr_t a, size_t n) {
        if (!a) return false;
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery((LPCVOID)a, &m, sizeof m)) return false;
        if (m.State != MEM_COMMIT || (m.Protect & PAGE_GUARD) || (m.Protect & 0xFF) == PAGE_NOACCESS) return false;
        return a + n <= (uintptr_t)m.BaseAddress + m.RegionSize;
    }
    inline bool Read(uintptr_t a, void* o, size_t n) {
        if (!Valid(a, n)) return false;
        __try { memcpy(o, (const void*)a, n); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        return true;
    }
    template <class T> inline bool ReadT(uintptr_t a, T& o) { return Read(a, &o, sizeof(T)); }

    inline uintptr_t ModuleBase(const wchar_t* name) {
        HMODULE mods[1024]; DWORD need = 0;
        if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return 0;
        for (DWORD i = 0; i < need / sizeof(HMODULE); ++i) {
            wchar_t p[MAX_PATH]{};
            if (GetModuleFileNameExW(GetCurrentProcess(), mods[i], p, MAX_PATH)) {
                std::wstring n = p; auto s = n.find_last_of(L"\\/");
                if (s != std::wstring::npos && _wcsicmp(n.c_str() + s + 1, name) == 0) return (uintptr_t)mods[i];
            }
        }
        return 0;
    }
    inline size_t ModuleSize(uintptr_t b) {
        if (!b) return 0;
        auto d = (PIMAGE_DOS_HEADER)b;
        if (d->e_magic != IMAGE_DOS_SIGNATURE) return 0;
        auto nt = (PIMAGE_NT_HEADERS)(b + d->e_lfanew);
        return nt->Signature == IMAGE_NT_SIGNATURE ? nt->OptionalHeader.SizeOfImage : 0;
    }
    inline std::string Hex(uintptr_t v) { char b[32]; sprintf_s(b, "0x%llX", (unsigned long long)v); return b; }

    inline bool Pattern(const uint8_t* d, size_t n, const std::vector<int>& s) {
        if (s.size() > n) return false;
        for (size_t i = 0; i + s.size() <= n; ++i) {
            bool ok = true;
            for (size_t j = 0; j < s.size(); ++j)
                if (s[j] >= 0 && d[i + j] != (uint8_t)s[j]) { ok = false; break; }
            if (ok) return true;
        }
        return false;
    }
    inline std::vector<int> ParsePattern(const char* s) {
        std::vector<int> o; size_t i = 0;
        while (s[i]) {
            while (s[i] == ' ') ++i;
            if (!s[i]) break;
            if (s[i] == '?' || s[i] == '*') { o.push_back(-1); ++i; while (s[i] == '?' || s[i] == '*') ++i; }
            else { o.push_back((int)strtoul(std::string(s + i, 2).c_str(), nullptr, 16)); i += 2; }
        }
        return o;
    }

    struct Entry { std::string name; uint64_t rva = 0; bool isData = false; std::string type; };
    struct DumpFile { std::string module; std::vector<Entry> entries; };
    struct Resolved { uintptr_t abs = 0, value = 0, ripTarget = 0; bool readable = false, ripOk = false, patternOk = false; std::string error; };

    inline std::vector<DumpFile> LoadDumps(const std::wstring& dir) {
        std::vector<DumpFile> out;
        std::error_code ec;
        for (auto& p : std::filesystem::directory_iterator(dir, ec)) {
            if (ec || !p.is_regular_file() || p.path().extension() != ".json") continue;
            try {
                auto j = nlohmann::ordered_json::parse(std::ifstream(p.path()));
                for (auto& [mod, body] : j.items()) {
                    if (!body.is_object() || mod == "qwords") continue;
                    DumpFile f; f.module = mod;
                    for (auto& [name, info] : body.items()) {
                        if (!info.is_object() || !info.contains("offset")) continue;
                        Entry e; e.name = name;
                        e.rva = std::stoull(info["offset"].get<std::string>(), nullptr, 16);
                        if (info.contains("type")) e.type = info["type"].get<std::string>();
                        f.entries.push_back(std::move(e));
                    }
                    if (!f.entries.empty()) out.push_back(std::move(f));
                }
                if (j.contains("qwords")) {
                    std::string owner = p.path().stem().string() + ".dll";
                    DumpFile* t = nullptr;
                    for (auto& f : out) if (f.module == owner) t = &f;
                    if (!t) { out.push_back({ owner, {} }); t = &out.back(); }
                    for (auto& [k, info] : j["qwords"].items()) {
                        if (!info.contains("rva")) continue;
                        Entry e; e.name = info.value("resolved_name", k);
                        e.rva = std::stoull(info["rva"].get<std::string>(), nullptr, 16);
                        e.isData = true; e.type = info.value("type", "");
                        t->entries.push_back(std::move(e));
                    }
                }
            }
            catch (...) {}
        }
        return out;
    }

    inline bool ResolveRip(uintptr_t fn, uintptr_t& t) {
        uint8_t b[48]{};
        if (!Read(fn, b, sizeof b)) return false;
        for (int i = 0; i < 40; ++i)
            if (b[i] == 0x48 && (b[i + 1] == 0x8D || b[i + 1] == 0x8B) && (b[i + 2] & 0xC7) == 0x05) {
                int32_t d = 0; memcpy(&d, b + i + 3, 4);
                t = fn + i + 7 + d; return true;
            }
        return false;
    }

} // namespace fd

// ============================================================================
//  ================  DLL  =================
// ============================================================================
#ifndef FD_LOADER
namespace fd {

    static HMODULE g_self = nullptr;
    static std::vector<DumpFile> g_files;
    static std::mutex g_mtx;

    namespace scan {
        inline void Reload() {
            std::lock_guard lk(g_mtx);
            g_files = LoadDumps(SelfDir(g_self) + L"\\dumps");
            LogFile("scan: %zu files from %ls", g_files.size(), (SelfDir(g_self) + L"\\dumps").c_str());
        }
        inline const std::vector<DumpFile>& Files() { return g_files; }

        inline Resolved Resolve(const Entry& e, uintptr_t base, const std::vector<int>& pat) {
            Resolved r;
            if (!base) { r.error = "module not loaded"; return r; }
            r.abs = base + e.rva;
            if (!Valid(r.abs, 1)) { r.error = "unmapped"; return r; }
            r.readable = true;
            if (e.isData) { uintptr_t v = 0; if (ReadT(r.abs, v)) r.value = v; }
            else {
                if (!pat.empty()) {
                    size_t n = ModuleSize(base);
                    std::vector<uint8_t> buf(n);
                    if (Read(base, buf.data(), n)) r.patternOk = Pattern(buf.data(), n, pat);
                }
                uintptr_t t = 0;
                if (ResolveRip(r.abs, t)) { r.ripTarget = t; r.ripOk = Valid(t, 1); }
            }
            return r;
        }

        inline bool WriteDump(const std::wstring& path, std::string& err) {
            try {
                nlohmann::ordered_json root;
                root["generated"] = std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
                root["modules"] = nlohmann::ordered_json::object();
                for (auto& f : g_files) {
                    uintptr_t base = ModuleBase(std::wstring(f.module.begin(), f.module.end()).c_str());
                    auto& arr = root["modules"][f.module];
                    arr = nlohmann::ordered_json::array();
                    for (auto& e : f.entries) {
                        Resolved r = Resolve(e, base, {});
                        nlohmann::ordered_json o;
                        o["name"] = e.name; o["rva"] = Hex(e.rva);
                        o["abs"] = Hex(r.abs); o["valid"] = r.readable;
                        if (e.isData) o["value"] = Hex(r.value);
                        if (r.ripOk) o["rip_target"] = Hex(r.ripTarget);
                        arr.push_back(o);
                    }
                }
                std::ofstream(path) << root.dump(4);
                return true;
            }
            catch (const std::exception& ex) { err = ex.what(); return false; }
        }
    } // namespace scan

    namespace ui { void Draw(bool* open, bool* unload); }

    namespace hook {
        using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
        using ResizeFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

        static PresentFn oPresent; static ResizeFn oResize;
        static WNDPROC oWnd; static HWND g_hwnd;
        static bool g_init, g_open = true, g_unload;

        static void Style() {
            auto& s = ImGui::GetStyle();
            s.WindowRounding = 6; s.FrameRounding = 4; s.GrabRounding = 4; s.ScrollbarRounding = 4;
            s.Colors[ImGuiCol_WindowBg] = { 0.06f,0.06f,0.07f,0.97f };
            s.Colors[ImGuiCol_Border] = { 0.24f,0.55f,0.95f,0.55f };
            s.Colors[ImGuiCol_Button] = { 0.14f,0.30f,0.55f,0.85f };
            s.Colors[ImGuiCol_ButtonHovered] = { 0.20f,0.42f,0.75f,0.95f };
            s.Colors[ImGuiCol_Header] = { 0.14f,0.30f,0.55f,0.70f };
        }

        static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
            if (g_open) {
                if (m == WM_KEYDOWN && w == VK_INSERT) { g_open = false; return 0; }
                ImGui_ImplWin32_WndProcHandler(h, m, w, l);
                bool mouse = m >= WM_MOUSEFIRST && m <= WM_MOUSELAST;
                bool keys = m >= WM_KEYFIRST && m <= WM_KEYLAST;
                if (mouse || keys) return 0;
            }
            return CallWindowProcW(oWnd, h, m, w, l);
        }

        static HRESULT __stdcall hkResize(IDXGISwapChain* sc, UINT n, UINT W, UINT H, DXGI_FORMAT f, UINT fl) {
            if (g_init) { ImGui_ImplDX11_InvalidateDeviceObjects(); ImGui::GetIO().DisplaySize = { (float)W,(float)H }; }
            HRESULT hr = oResize(sc, n, W, H, f, fl);
            if (g_init) ImGui_ImplDX11_CreateDeviceObjects();
            return hr;
        }

        static HRESULT __stdcall hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
            if (g_unload) {
                ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
                MH_DisableHook(MH_ALL_HOOKS); MH_Uninitialize();
                SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)oWnd);
                FreeLibraryAndExitThread(g_self, 0);
            }
            if (!g_init) {
                DXGI_SWAP_CHAIN_DESC d{};
                if (FAILED(sc->GetDesc(&d))) return oPresent(sc, sync, flags);
                g_hwnd = d.OutputWindow;
                ID3D11Device* dev = nullptr;
                if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&dev))) return oPresent(sc, sync, flags);
                ID3D11DeviceContext* ctx = nullptr; dev->GetImmediateContext(&ctx);
                IMGUI_CHECKVERSION(); ImGui::CreateContext();
                Style(); ImGui_ImplWin32_Init(g_hwnd); ImGui_ImplDX11_Init(dev, ctx);
                oWnd = (WNDPROC)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)WndProc);
                g_init = true; ctx->Release(); dev->Release();
                LogFile("hook: imgui ready on hwnd %p", (void*)g_hwnd);
            }
            if (GetAsyncKeyState(VK_INSERT) & 1) g_open = !g_open;

            ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
            if (g_open) ui::Draw(&g_open, &g_unload);
            ImGui::Render();

            ID3D11Device* dev = nullptr; sc->GetDevice(__uuidof(ID3D11Device), (void**)&dev);
            if (dev) {
                ID3D11DeviceContext* ctx = nullptr; dev->GetImmediateContext(&ctx);
                ID3D11Texture2D* bb = nullptr;
                if (ctx && SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) {
                    ID3D11RenderTargetView* rtv = nullptr;
                    if (SUCCEEDED(dev->CreateRenderTargetView(bb, nullptr, &rtv)) && rtv) {
                        ctx->OMSetRenderTargets(1, &rtv, nullptr);
                        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                        rtv->Release();
                    }
                    bb->Release();
                }
                if (ctx) ctx->Release();
                dev->Release();
            }
            return oPresent(sc, sync, flags);
        }

        inline bool Install() {
            if (MH_Initialize() != MH_OK) { LogFile("install: MH_Initialize failed"); return false; }

            // نافذة وهمية مخفية بدل الاعتماد على GetForegroundWindow
            WNDCLASSEXW wc{ sizeof wc };
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"FD_DUMMY";
            RegisterClassExW(&wc);
            HWND dummy = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 64, 64,
                nullptr, nullptr, wc.hInstance, nullptr);

            DXGI_SWAP_CHAIN_DESC d{};
            d.BufferCount = 1; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.OutputWindow = dummy ? dummy : GetForegroundWindow();
            d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

            IDXGISwapChain* sc = nullptr; ID3D11Device* dev = nullptr;
            ID3D11DeviceContext* ctx = nullptr; D3D_FEATURE_LEVEL fl{};
            HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, &fl, &ctx);
            if (FAILED(hr)) {
                LogFile("install: device 0x%08X", hr);
                if (dummy) DestroyWindow(dummy);
                return false;
            }

            void** vt = *(void***)sc;
            MH_CreateHook(vt[8], &hkPresent, (void**)&oPresent);
            MH_CreateHook(vt[13], &hkResize, (void**)&oResize);
            MH_STATUS st = MH_EnableHook(MH_ALL_HOOKS);
            if (ctx) ctx->Release(); if (dev) dev->Release(); sc->Release();
            if (dummy) DestroyWindow(dummy);
            if (st != MH_OK) { LogFile("install: MH_EnableHook %d", st); return false; }
            LogFile("install: ok");
            return true;
        }
    } // namespace hook

    // ---------------- ui ----------------
    namespace ui {
        static char g_flt[128]{}, g_pat[256]{};
        static int g_idx = 0;
        static bool g_onlyValid = false;
        static std::string g_st;

        static void Copy(const std::string& s) { ImGui::SetClipboardText(s.c_str()); }

        void Draw(bool* open, bool* unload) {
            if (!ImGui::Begin("FiveM Offsets Dumper", open)) { ImGui::End(); return; }
            ImGui::SetWindowSize({ 980,620 }, ImGuiCond_FirstUseEver);

            if (ImGui::Button("Reload")) { scan::Reload(); g_st = "reloaded"; }
            ImGui::SameLine(); if (ImGui::Button("Unload")) *unload = true;
            ImGui::SameLine(); ImGui::TextDisabled("INSERT = toggle");

            auto& files = scan::Files();
            if (g_idx >= (int)files.size()) g_idx = files.empty() ? 0 : (int)files.size() - 1;
            ImGui::SetNextItemWidth(320);
            if (ImGui::BeginCombo("Module", files.empty() ? "-" : files[g_idx].module.c_str())) {
                for (int i = 0; i < (int)files.size(); ++i)
                    if (ImGui::Selectable(files[i].module.c_str(), i == g_idx)) g_idx = i;
                ImGui::EndCombo();
            }
            ImGui::SameLine(); ImGui::SetNextItemWidth(260);
            ImGui::InputTextWithHint("##p", "pattern 48 8D 05 ?? ?? ?? ??", g_pat, sizeof g_pat);
            ImGui::SameLine(); ImGui::Checkbox("valid only", &g_onlyValid);
            ImGui::SameLine(); ImGui::SetNextItemWidth(200);
            ImGui::InputTextWithHint("##f", "search...", g_flt, sizeof g_flt);
            ImGui::Separator();

            if (files.empty()) ImGui::TextDisabled("no dumps in 'dumps' folder");
            else {
                auto& f = files[g_idx];
                uintptr_t base = ModuleBase(std::wstring(f.module.begin(), f.module.end()).c_str());
                ImGui::Text("base %s  size 0x%zX  entries %zu",
                    base ? Hex(base).c_str() : "NOT LOADED", ModuleSize(base), f.entries.size());
                auto pat = ParsePattern(g_pat);
                std::string flt = g_flt;

                if (ImGui::BeginTable("t", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                    ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp, { 0,430 })) {
                    ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
                    ImGui::TableSetupColumn("rva", ImGuiTableColumnFlags_WidthFixed, 110);
                    ImGui::TableSetupColumn("abs", ImGuiTableColumnFlags_WidthFixed, 150);
                    ImGui::TableSetupColumn("value / rip", ImGuiTableColumnFlags_WidthStretch, 0.30f);
                    ImGui::TableSetupColumn("##a", ImGuiTableColumnFlags_WidthFixed, 96);
                    ImGui::TableHeadersRow();
                    ImGuiListClipper c; c.Begin((int)f.entries.size());
                    while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; ++i) {
                        auto& e = f.entries[i];
                        if (!flt.empty() && e.name.find(flt) == std::string::npos) continue;
                        Resolved r = scan::Resolve(e, base, pat);
                        if (g_onlyValid && !r.readable) continue;
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(e.name.c_str());
                        ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("%s", Hex(e.rva).c_str());
                        ImGui::TableSetColumnIndex(2);
                        r.readable ? ImGui::TextColored({ 0.45f,0.85f,0.55f,1 }, "%s", Hex(r.abs).c_str())
                            : ImGui::TextColored({ 0.85f,0.40f,0.40f,1 }, "%s", r.error.c_str());
                        ImGui::TableSetColumnIndex(3);
                        if (e.isData && r.value) ImGui::Text("%s", Hex(r.value).c_str());
                        if (r.ripOk) ImGui::TextColored({ 0.55f,0.75f,1,1 }, "-> %s", Hex(r.ripTarget).c_str());
                        if (!pat.empty() && r.patternOk) ImGui::TextColored({ 0.55f,0.95f,0.60f,1 }, "hit");
                        ImGui::TableSetColumnIndex(4);
                        if (ImGui::SmallButton("abs")) Copy(Hex(r.abs));
                        ImGui::SameLine(); if (ImGui::SmallButton("rva")) Copy(Hex(e.rva));
                        if (r.ripOk) { ImGui::SameLine(); if (ImGui::SmallButton("rip")) Copy(Hex(r.ripTarget)); }
                    }
                    c.End(); ImGui::EndTable();
                }
                if (ImGui::Button("Dump all")) {
                    auto out = ExeDir() + L"\\dump_" + std::to_wstring(GetTickCount64()) + L".json";
                    std::string err;
                    g_st = scan::WriteDump(out, err) ? "dumped" : "fail: " + err;
                }
            }
            if (!g_st.empty()) { ImGui::Separator(); ImGui::TextDisabled("%s", g_st.c_str()); }
            ImGui::End();
        }
    } // namespace ui

    static DWORD WINAPI Main(LPVOID) {
        for (int i = 0; i < 200; ++i) {
            if (ModuleBase(L"citizen-game-main.dll") && ModuleBase(L"d3d11.dll")) break;
            Sleep(150);
        }
        LogFile("main: modules ready (game=%d d3d11=%d)",
            ModuleBase(L"citizen-game-main.dll") != 0, ModuleBase(L"d3d11.dll") != 0);
        scan::Reload();
        for (int i = 0; i < 100; ++i) { if (hook::Install()) return 0; Sleep(250); }
        LogFile("main: hook install gave up");
        return 0;
    }
} // namespace fd

BOOL APIENTRY DllMain(HMODULE h, DWORD r, LPVOID) {
    if (r == DLL_PROCESS_ATTACH) {
        fd::g_self = h; DisableThreadLibraryCalls(h);
        fd::LogFile("dll attached in pid %lu", GetCurrentProcessId());
        CreateThread(nullptr, 0, fd::Main, nullptr, 0, nullptr);
    }
    return TRUE;
}

// ============================================================================
//  ================  LOADER  =================
// ============================================================================
#else
namespace fd::inj {
    struct Target { DWORD pid; std::wstring exe; bool hasWindow; bool loaded; };

    static std::set<DWORD> GameWindows() {
        std::set<DWORD> o;
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            wchar_t c[64]{}; GetClassNameW(h, c, 64);
            if (_wcsicmp(c, L"grcWindow") == 0 || _wcsicmp(c, L"CitizenFX") == 0) {
                DWORD p = 0; GetWindowThreadProcessId(h, &p);
                if (p) ((std::set<DWORD>*)lp)->insert(p);
            }
            return TRUE;
            }, (LPARAM)&o);
        return o;
    }

    inline std::vector<Target> List(bool all) {
        std::vector<Target> o; auto w = GameWindows();
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (s == INVALID_HANDLE_VALUE) return o;
        PROCESSENTRY32W pe{ sizeof pe };
        if (Process32FirstW(s, &pe)) do {
            std::wstring n = pe.szExeFile;
            if (!all && n.find(L"GTAProcess") == std::wstring::npos && n.find(L"FiveM") == std::wstring::npos) continue;
            Target t{}; t.pid = pe.th32ProcessID; t.exe = n; t.hasWindow = w.count(t.pid) > 0;
            HANDLE m = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, t.pid);
            if (m != INVALID_HANDLE_VALUE) {
                MODULEENTRY32W me{ sizeof me };
                if (Module32FirstW(m, &me)) do {
                    if (_wcsicmp(me.szModule, L"dumper.dll") == 0) { t.loaded = true; break; }
                } while (Module32NextW(m, &me));
                CloseHandle(m);
            }
            o.push_back(std::move(t));
        } while (Process32NextW(s, &pe));
        CloseHandle(s);
        return o;
    }

    inline bool Inject(DWORD pid, const std::wstring& dll, std::string& err) {
        HANDLE p = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!p) { err = "OpenProcess (" + std::to_string(GetLastError()) + ")"; return false; }
        SIZE_T n = (dll.size() + 1) * sizeof(wchar_t);
        void* r = VirtualAllocEx(p, nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!r) { err = "VirtualAllocEx"; CloseHandle(p); return false; }
        if (!WriteProcessMemory(p, r, dll.c_str(), n, nullptr)) {
            err = "WriteProcessMemory"; VirtualFreeEx(p, r, 0, MEM_RELEASE); CloseHandle(p); return false;
        }
        auto fn = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
        HANDLE th = CreateRemoteThread(p, nullptr, 0, fn, r, 0, nullptr);
        if (!th) { err = "CreateRemoteThread (" + std::to_string(GetLastError()) + ")"; VirtualFreeEx(p, r, 0, MEM_RELEASE); CloseHandle(p); return false; }
        WaitForSingleObject(th, 15000);
        DWORD code = 0; GetExitCodeThread(th, &code);
        CloseHandle(th);
        // لو الثريد لسا شغال ما نحرر المسار من تحت رجوله
        if (code == 259) { err = "timeout (dll hung in DllMain)"; CloseHandle(p); return false; }
        VirtualFreeEx(p, r, 0, MEM_RELEASE); CloseHandle(p);
        if (!code) { err = "LoadLibraryW = 0 (x64? deps?)"; return false; }
        return true;
    }

    inline bool Eject(DWORD pid, std::string& err) {
        HANDLE p = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!p) { err = "OpenProcess"; return false; }
        uintptr_t base = 0, rk32 = 0;
        HANDLE m = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (m == INVALID_HANDLE_VALUE) { err = "snapshot"; CloseHandle(p); return false; }
        MODULEENTRY32W me{ sizeof me };
        if (Module32FirstW(m, &me)) do {
            if (_wcsicmp(me.szModule, L"dumper.dll") == 0) base = (uintptr_t)me.modBaseAddr;
            if (_wcsicmp(me.szModule, L"kernel32.dll") == 0) rk32 = (uintptr_t)me.modBaseAddr;
        } while (Module32NextW(m, &me));
        CloseHandle(m);
        if (!base || !rk32) { err = "module not found"; CloseHandle(p); return false; }
        uintptr_t lk32 = (uintptr_t)GetModuleHandleW(L"kernel32.dll");
        uintptr_t lfree = (uintptr_t)GetProcAddress((HMODULE)lk32, "FreeLibrary");
        HANDLE th = CreateRemoteThread(p, nullptr, 0, (LPTHREAD_START_ROUTINE)(rk32 + (lfree - lk32)), (void*)base, 0, nullptr);
        if (!th) { err = "CreateRemoteThread"; CloseHandle(p); return false; }
        WaitForSingleObject(th, 10000);
        CloseHandle(th); CloseHandle(p);
        return true;
    }

    // يكتب dumper.dll جنب loader.exe (مش في %TEMP%) عشان dumps تنقرأ و Eject يلقى الموديول
    inline bool ExtractSelf(std::wstring& out, std::string& err) {
        HMODULE s = GetModuleHandleW(nullptr);
        HRSRC r = FindResourceW(s, MAKEINTRESOURCEW(IDR_DUMPER), MAKEINTRESOURCEW(10));
        if (!r) { err = "no embedded dll"; return false; }
        DWORD n = SizeofResource(s, r);
        void* d = LockResource(LoadResource(s, r));
        if (!d || !n) { err = "lock"; return false; }
        out = ExeDir() + L"\\dumper.dll";
        HANDLE f = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) { err = "write next to loader"; return false; }
        DWORD w = 0; WriteFile(f, d, n, &w, nullptr); CloseHandle(f);
        return w == n;
    }
} // namespace fd::inj

namespace {
    ID3D11Device* g_dev; ID3D11DeviceContext* g_ctx; IDXGISwapChain* g_sc;
    ID3D11RenderTargetView* g_rtv; HWND g_hwnd; bool g_run = true;
    std::deque<std::string> g_log; std::vector<fd::inj::Target> g_t;
    int g_sel = -1; bool g_all = false, g_auto = false; char g_custom[MAX_PATH]{};

    void Log(const std::string& s) {
        SYSTEMTIME t; GetLocalTime(&t);
        char b[512]; sprintf_s(b, "[%02d:%02d:%02d] %s", t.wHour, t.wMinute, t.wSecond, s.c_str());
        g_log.push_back(b); if (g_log.size() > 300) g_log.pop_front();
        fd::LogFile("loader: %s", s.c_str());
    }
    void Refresh() { g_t = fd::inj::List(g_all); if (g_sel >= (int)g_t.size()) g_sel = g_t.empty() ? -1 : 0; }

    void DoInject() {
        if (g_sel < 0 || g_sel >= (int)g_t.size()) { Log("no target"); return; }
        auto& t = g_t[g_sel];
        if (t.exe.find(L"GTAProcess") == std::wstring::npos)
            Log("warning: " + fd::Narrow(t.exe) + " - inject into GTAProcess.exe");

        std::wstring dll;
        if (g_custom[0]) dll = fd::Widen(g_custom);
        else {
            dll = fd::ExeDir() + L"\\dumper.dll";
            if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
                std::string e;
                if (!fd::inj::ExtractSelf(dll, e)) { Log("dumper.dll missing next to loader: " + e); return; }
            }
        }
        std::string e;
        fd::inj::Inject(t.pid, dll, e) ? Log("injected -> " + std::to_string(t.pid)) : Log("inject: " + e);
        Refresh();
    }

    LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return true;
        if (m == WM_SIZE && g_dev) {
            if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
            if (w != SIZE_MINIMIZED) {
                ID3D11Texture2D* b = nullptr;
                g_sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&b);
                if (b) { g_dev->CreateRenderTargetView(b, nullptr, &g_rtv); b->Release(); }
            }
            return 0;
        }
        if (m == WM_DESTROY) { g_run = false; PostQuitMessage(0); return 0; }
        return DefWindowProcW(h, m, w, l);
    }

    void Frame() {
        if (g_t.empty()) Refresh();
        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
        ImGui::SetNextWindowPos({ 0,0 }); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("##r", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::TextColored({ 0.35f,0.65f,1,1 }, "FiveM Offsets Dumper");
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 90);
        if (ImGui::Button("Refresh")) Refresh();
        ImGui::Separator();

        if (ImGui::BeginTable("p", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, { 0,240 })) {
            ImGui::TableSetupColumn("PID", ImGuiTableColumnFlags_WidthFixed, 60);
            ImGui::TableSetupColumn("process", ImGuiTableColumnFlags_WidthStretch, 0.5f);
            ImGui::TableSetupColumn("state", ImGuiTableColumnFlags_WidthFixed, 150);
            ImGui::TableSetupColumn("dll", ImGuiTableColumnFlags_WidthFixed, 70);
            ImGui::TableHeadersRow();
            for (int i = 0; i < (int)g_t.size(); ++i) {
                auto& t = g_t[i];
                const std::string nm = fd::Narrow(t.exe);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::Text("%lu", t.pid);
                ImGui::TableSetColumnIndex(1);
                if (ImGui::Selectable(nm.c_str(), g_sel == i, ImGuiSelectableFlags_SpanAllColumns)) g_sel = i;
                ImGui::TableSetColumnIndex(2);
                ImGui::TextColored(t.hasWindow ? ImVec4(0.45f, 0.9f, 0.5f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1),
                    t.hasWindow ? "game window" : "no window");
                ImGui::TableSetColumnIndex(3);
                ImGui::TextColored(t.loaded ? ImVec4(0.45f, 0.9f, 0.5f, 1) : ImVec4(0.6f, 0.6f, 0.6f, 1),
                    t.loaded ? "loaded" : "-");
            }
            ImGui::EndTable();
        }
        ImGui::Checkbox("show all", &g_all);
        ImGui::SameLine(); ImGui::Checkbox("auto-inject", &g_auto);
        ImGui::SetNextItemWidth(420);
        ImGui::InputTextWithHint("##c", "custom DLL (empty = embedded)", g_custom, MAX_PATH);
        ImGui::SameLine(); if (ImGui::Button("Inject", { 90,0 })) DoInject();
        ImGui::SameLine();
        if (ImGui::Button("Eject", { 90,0 })) {
            if (g_sel >= 0 && g_sel < (int)g_t.size()) {
                std::string e;
                fd::inj::Eject(g_t[g_sel].pid, e) ? Log("ejected") : Log("eject: " + e);
                Refresh();
            }
            else Log("no target");
        }
        ImGui::Separator();
        ImGui::BeginChild("log", { 0,170 }, true);
        for (auto& l : g_log) ImGui::TextUnformatted(l.c_str());
        ImGui::EndChild();
        ImGui::End();

        ImGui::Render();
        float c[4]{ 0.05f,0.05f,0.06f,1 };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, c);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_sc->Present(1, 0);

        if (g_auto&& g_sel >= 0 && g_sel < (int)g_t.size()) {
            auto& t = g_t[g_sel];
            if (t.hasWindow && !t.loaded) DoInject();
        }
    }

    bool IsElevated() {
        HANDLE t = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
        TOKEN_ELEVATION ev{}; DWORD n = 0;
        bool r = GetTokenInformation(t, TokenElevation, &ev, sizeof ev, &n) && ev.TokenIsElevated;
        CloseHandle(t);
        return r;
    }
    bool RelaunchAdmin() {
        wchar_t p[MAX_PATH]{}; GetModuleFileNameW(nullptr, p, MAX_PATH);
        return (INT_PTR)ShellExecuteW(nullptr, L"runas", p, nullptr, fd::ExeDir().c_str(), SW_SHOWNORMAL) > 32;
    }
} // namespace

int WINAPI wWinMain(HINSTANCE hI, HINSTANCE, PWSTR, int) {
    if (!IsElevated()) { RelaunchAdmin(); return 0; }

    WNDCLASSEXW wc{ sizeof wc };
    wc.style = CS_CLASSDC; wc.lpfnWndProc = WndProc; wc.hInstance = hI;
    wc.lpszClassName = L"FDLoader"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"FiveM Dumper Loader", WS_OVERLAPPEDWINDOW,
        300, 200, 780, 620, nullptr, nullptr, hI, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = g_hwnd;
    sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION, &sd, &g_sc, &g_dev, &fl, &g_ctx))) return 1;
    ID3D11Texture2D* bb; g_sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv); bb->Release();
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGui_ImplWin32_Init(g_hwnd); ImGui_ImplDX11_Init(g_dev, g_ctx);
    ShowWindow(g_hwnd, SW_SHOW); UpdateWindow(g_hwnd);
    fd::LogFile("loader started, dir %ls", fd::ExeDir().c_str());
    Refresh();
    MSG m{};
    while (g_run) { while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Frame(); }
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    return 0;
}
#endif