#include "../shared/common.hpp"
#include "injector.hpp"
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <d3d11.h>
#include <deque>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static ID3D11Device* g_dev; static ID3D11DeviceContext* g_ctx; static IDXGISwapChain* g_sc;
static ID3D11RenderTargetView* g_rtv;
static HWND g_hwnd;
static bool g_run = true;
static std::deque<std::string> g_log;
static std::vector<fd::inj::Target> g_targets;
static int g_sel = -1;
static bool g_all = false;
static bool g_auto = false;
static char g_custom[MAX_PATH]{};

static void Log(const std::string& s) {
    SYSTEMTIME t; GetLocalTime(&t);
    char b[512];
    sprintf_s(b, "[%02d:%02d:%02d] %s", t.wHour, t.wMinute, t.wSecond, s.c_str());
    g_log.push_back(b);
    if (g_log.size() > 300) g_log.pop_front();
}

static void Refresh() {
    g_targets = fd::inj::List(g_all);
    if (g_sel >= (int)g_targets.size()) g_sel = g_targets.empty() ? -1 : 0;
}

static void DoInject() {
    if (g_sel < 0 || g_sel >= (int)g_targets.size()) { Log("no target selected"); return; }
    auto& t = g_targets[g_sel];
    std::wstring dll;
    if (g_custom[0]) dll = std::wstring(g_custom);
    else {
        std::string err;
        if (!fd::inj::ExtractSelfDll(dll, err)) { Log("extract failed: " + err); return; }
    }
    std::string err;
    if (fd::inj::Inject(t.pid, dll, err)) Log("injected into " + std::to_string(t.pid));
    else Log("inject failed: " + err);
    Refresh();
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return true;
    if (m == WM_SIZE && g_dev) {
        if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
        if (w != SIZE_MINIMIZED) {
            ID3D11Texture2D* bb = nullptr;
            g_sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
            if (bb) { g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv); bb->Release(); }
        }
        return 0;
    }
    if (m == WM_DESTROY) { g_run = false; PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static void Frame() {
    if (!g_targets.size()) Refresh();

    ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({ 0,0 }); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);

    ImGui::TextColored({ 0.35f,0.65f,1,1 }, "FiveM Offsets Dumper");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 90);
    if (ImGui::Button("Refresh")) Refresh();
    ImGui::Separator();

    if (ImGui::BeginTable("p", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, { 0, 240 })) {
        ImGui::TableSetupColumn("PID", ImGuiTableColumnFlags_WidthFixed, 60);
        ImGui::TableSetupColumn("process", ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn("state", ImGuiTableColumnFlags_WidthFixed, 150);
        ImGui::TableSetupColumn("dumper", ImGuiTableColumnFlags_WidthFixed, 70);
        ImGui::TableHeadersRow();
        for (int i = 0; i < (int)g_targets.size(); ++i) {
            auto& t = g_targets[i];
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::Text("%lu", t.pid);
            ImGui::TableSetColumnIndex(1);
            if (ImGui::Selectable(t.exe.c_str(), g_sel == i, ImGuiSelectableFlags_SpanAllColumns)) g_sel = i;
            ImGui::TableSetColumnIndex(2);
            ImGui::TextColored(t.hasWindow ? ImVec4(0.45f, 0.9f, 0.5f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1),
                t.hasWindow ? "game window" : "no window");
            ImGui::TableSetColumnIndex(3);
            ImGui::TextColored(t.loaded ? ImVec4(0.45f, 0.9f, 0.5f, 1) : ImVec4(0.6f, 0.6f, 0.6f, 1),
                t.loaded ? "loaded" : "-");
        }
        ImGui::EndTable();
    }

    ImGui::Checkbox("show all processes", &g_all);
    ImGui::SameLine(); ImGui::Checkbox("auto-inject when window found", &g_auto);
    ImGui::SetNextItemWidth(420);
    ImGui::InputTextWithHint("##custom", "custom DLL (empty = embedded)", g_custom, MAX_PATH);
    ImGui::SameLine();
    if (ImGui::Button("Inject", { 90,0 })) DoInject();
    ImGui::SameLine();
    if (ImGui::Button("Eject", { 90,0 })) {
        if (g_sel >= 0) { std::string e; if (fd::inj::Eject(g_targets[g_sel].pid, e)) Log("ejected"); else Log("eject: " + e); Refresh(); }
    }

    ImGui::Separator();
    ImGui::BeginChild("log", { 0, 170 }, true);
    for (auto& l : g_log) ImGui::TextUnformatted(l.c_str());
    ImGui::EndChild();
    ImGui::End();

    ImGui::Render();
    float clear[4]{ 0.05f,0.05f,0.06f,1 };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_sc->Present(1, 0);

    if (g_auto && g_sel >= 0 && g_sel < (int)g_targets.size()) {
        auto& t = g_targets[g_sel];
        if (t.hasWindow && !t.loaded) DoInject();
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    WNDCLASSEXW wc{ sizeof wc };
    wc.style = CS_CLASSDC; wc.lpfnWndProc = WndProc; wc.hInstance = hInst;
    wc.lpszClassName = L"FDLoader"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"FiveM Dumper Loader", WS_OVERLAPPEDWINDOW,
        300, 200, 780, 620, nullptr, nullptr, hInst, nullptr);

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
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui_ImplWin32_Init(g_hwnd); ImGui_ImplDX11_Init(g_dev, g_ctx);

    ShowWindow(g_hwnd, SW_SHOW); UpdateWindow(g_hwnd);
    Refresh();

    MSG msg{};
    while (g_run) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        Frame();
    }
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    return 0;
}