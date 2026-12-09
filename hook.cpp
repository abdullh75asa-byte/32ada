#include "hook.hpp"
#include "ui.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <minhook.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace fd::hook {

    using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
    using ResizeFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

    static PresentFn oPresent = nullptr;
    static ResizeFn  oResize = nullptr;
    static WNDPROC   oWndProc = nullptr;
    static HWND      g_hwnd = nullptr;
    static bool      g_init = false;
    static bool      g_open = true;
    static bool      g_unload = false;

    static void ApplyStyle() {
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 6.f; s.FrameRounding = 4.f; s.ScrollbarRounding = 4.f;
        s.GrabRounding = 4.f; s.WindowBorderSize = 1.f;
        auto& c = s.Colors;
        c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.06f, 0.07f, 0.97f);
        c[ImGuiCol_Border] = ImVec4(0.24f, 0.55f, 0.95f, 0.55f);
        c[ImGuiCol_Button] = ImVec4(0.14f, 0.30f, 0.55f, 0.85f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.20f, 0.42f, 0.75f, 0.95f);
        c[ImGuiCol_Header] = ImVec4(0.14f, 0.30f, 0.55f, 0.70f);
        c[ImGuiCol_Text] = ImVec4(0.90f, 0.92f, 0.95f, 1.f);
    }

    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (g_open) {
            if (m == WM_KEYDOWN && w == VK_INSERT) { g_open = false; return 0; }
            ImGui_ImplWin32_WndProcHandler(h, m, w, l);
            bool mouse = m >= WM_MOUSEFIRST && m <= WM_MOUSELAST;
            bool keys = (m >= WM_KEYFIRST && m <= WM_KEYLAST) && w != VK_INSERT;
            if (mouse || keys) return 0;
        }
        return CallWindowProcW(oWndProc, h, m, w, l);
    }

    static HRESULT __stdcall hkResize(IDXGISwapChain* sc, UINT n, UINT W, UINT H, DXGI_FORMAT f, UINT fl) {
        if (g_init) {
            ImGui_ImplDX11_InvalidateDeviceObjects();
            ImGui::GetIO().DisplaySize = ImVec2((float)W, (float)H);
        }
        HRESULT hr = oResize(sc, n, W, H, f, fl);
        if (g_init) ImGui_ImplDX11_CreateDeviceObjects();
        return hr;
    }

    static HRESULT __stdcall hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
        if (g_unload) {
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            MH_DisableHook(MH_ALL_HOOKS); MH_Uninitialize();
            SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)oWndProc);
            FreeLibraryAndExitThread(GetModuleHandleW(L"dumper.dll"), 0);
        }

        if (!g_init) {
            DXGI_SWAP_CHAIN_DESC d{};
            if (FAILED(sc->GetDesc(&d))) return oPresent(sc, sync, flags);
            g_hwnd = d.OutputWindow;
            ID3D11Device* dev = nullptr;
            if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&dev))) return oPresent(sc, sync, flags);
            ID3D11DeviceContext* ctx = nullptr;
            dev->GetImmediateContext(&ctx);

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            ApplyStyle();
            ImGui_ImplWin32_Init(g_hwnd);
            ImGui_ImplDX11_Init(dev, ctx);
            oWndProc = (WNDPROC)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)WndProc);
            g_init = true;
            ctx->Release();
            dev->Release();
        }

        if (GetAsyncKeyState(VK_INSERT) & 1) g_open = !g_open;

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        if (g_open) ui::Draw(&g_open, &g_unload);
        ImGui::Render();
    ctx_render:
        {
            ID3D11DeviceContext* c = nullptr;
            sc->GetDevice(__uuidof(ID3D11Device), (void**)&c);
            if (c) {
                ID3D11Device* d = nullptr; c->GetDevice(&d);
                ID3D11RenderTargetView* rtv = nullptr;
                ID3D11Texture2D* bb = nullptr;
                if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) {
                    d->CreateRenderTargetView(bb, nullptr, &rtv);
                    c->OMSetRenderTargets(1, &rtv, nullptr);
                    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                    rtv->Release(); bb->Release();
                }
                d->Release(); c->Release();
            }
        }
        return oPresent(sc, sync, flags);
    }

    bool Install() {
        if (MH_Initialize() != MH_OK) return false;
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferCount = 1;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = GetForegroundWindow();
        d.SampleDesc.Count = 1;
        d.Windowed = TRUE;
        d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        IDXGISwapChain* sc = nullptr;
        ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
        D3D_FEATURE_LEVEL fl{};
        if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
            nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, &fl, &ctx))) return false;

        void** vt = *(void***)sc;
        MH_CreateHook(vt[8], &hkPresent, (void**)&oPresent);
        MH_CreateHook(vt[13], &hkResize, (void**)&oResize);
        MH_EnableHook(MH_ALL_HOOKS);

        ctx->Release(); dev->Release(); sc->Release();
        return true;
    }

    void Uninstall() { g_unload = true; }
    bool MenuOpen() { return g_open; }
    void SetMenuOpen(bool v) { g_open = v; }
    void Toggle() { g_open = !g_open; }

} // namespace fd::hook