// istgui on Windows: a Win32 window drawn with Direct3D 11. Everything it
// needs is part of Windows 10 and the Windows SDK.
#include <d3d11.h>
#include <dxgi.h>
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "ui.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_resize_w = 0, g_resize_h = 0;
bool g_occluded = false;

void create_rtv() {
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (back) {
        g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

void release_rtv() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

bool create_device(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate = {60, 1};
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (hr == DXGI_ERROR_UNSUPPORTED)  // no GPU (remote desktop, VM): the software rasterizer
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                           &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) return false;
    create_rtv();
    return true;
}

void destroy_device() {
    release_rtv();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    g_swap = nullptr;
    g_ctx = nullptr;
    g_dev = nullptr;
}

// The back buffer as a 24-bit BMP.
bool save_bmp(const std::string& path, std::string& why) {
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (!back) {
        why = "no back buffer";
        return false;
    }
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ID3D11Texture2D* stage = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &stage))) {
        back->Release();
        why = "cannot create a staging texture";
        return false;
    }
    g_ctx->CopyResource(stage, back);
    back->Release();
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) {
        stage->Release();
        why = "cannot read the back buffer";
        return false;
    }
    int w = static_cast<int>(d.Width), h = static_cast<int>(d.Height);
    int row = (w * 3 + 3) & ~3;
    std::vector<unsigned char> px(static_cast<size_t>(row) * h);
    for (int y = 0; y < h; ++y) {
        const unsigned char* src = static_cast<const unsigned char*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
        unsigned char* dst = px.data() + static_cast<size_t>(h - 1 - y) * row;
        for (int x = 0; x < w; ++x) {  // RGBA -> BGR
            dst[x * 3 + 0] = src[x * 4 + 2];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 0];
        }
    }
    g_ctx->Unmap(stage, 0);
    stage->Release();
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        why = "cannot write " + path;
        return false;
    }
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof ih;
    fh.bfSize = static_cast<DWORD>(fh.bfOffBits + px.size());
    ih.biSize = sizeof ih;
    ih.biWidth = w;
    ih.biHeight = h;
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biCompression = BI_RGB;
    f.write(reinterpret_cast<const char*>(&fh), sizeof fh);
    f.write(reinterpret_cast<const char*>(&ih), sizeof ih);
    f.write(reinterpret_cast<const char*>(px.data()), static_cast<std::streamsize>(px.size()));
    return static_cast<bool>(f);
}

LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) return 0;
            g_resize_w = LOWORD(lp);
            g_resize_h = HIWORD(lp);
            return 0;
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU) return 0;  // no Alt menu
            break;
        case WM_DPICHANGED: {
            const RECT* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::string narrow(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

// The firmware image to upload: a .signed.bin or a dfu_application.zip.
std::string pick_firmware(HWND owner) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Firmware images (*.bin, *.zip)\0*.bin;*.zip\0All files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Firmware image";
    // Keep the working folder: cal_out is relative to it.
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return "";
    return narrow(path);
}

void show_message(const std::string& text, bool error) {
    // Attached to a console (run from PowerShell or cmd)? Print there too.
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", error ? stderr : stdout);
        std::fputs(text.c_str(), error ? stderr : stdout);
        std::fflush(error ? stderr : stdout);
        return;
    }
    std::wstring w(text.begin(), text.end());
    MessageBoxW(nullptr, w.c_str(), L"istgui", error ? MB_ICONERROR : MB_ICONINFORMATION);
}

}  // namespace

int main() {
    // Arguments as UTF-8 (main's argv is in the ANSI code page).
    std::vector<std::string> args;
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; i < argc; ++i) args.push_back(narrow(argv[i]));
        LocalFree(argv);
    }
    ist::gui::GuiOptions opts;
    try {
        opts = ist::gui::parse_gui_args(args);
    } catch (const ist::UsageError& e) {
        show_message(e.usage + "\nistgui: error: " + e.what() + "\n", true);
        return 2;
    }
    if (opts.help) {
        show_message(ist::gui::gui_usage(), false);
        return 0;
    }

    ImGui_ImplWin32_EnableDpiAwareness();
    float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    if (scale <= 0) scale = 1;

    WNDCLASSEXW wc{sizeof wc, CS_CLASSDC, wnd_proc, 0, 0, GetModuleHandleW(nullptr), nullptr, LoadCursorW(nullptr, MAKEINTRESOURCEW(32512))  /* IDC_ARROW */,
                   nullptr, nullptr, L"istgui", nullptr};
    wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512))  /* IDI_APPLICATION */;
    RegisterClassExW(&wc);
    int w = static_cast<int>(1600 * scale), h = static_cast<int>(960 * scale);
    if (!opts.screenshot.empty()) {  // a fixed size, so screenshots compare
        w = 1600;
        h = 960;
        scale = 1;
    }
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"istgui - ist hub, anchors and tags", WS_OVERLAPPEDWINDOW, 60, 40, w, h,
                              nullptr, nullptr, wc.hInstance, nullptr);
    if (!create_device(hwnd)) {
        destroy_device();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        show_message("istgui: Direct3D 11 is not available\n", true);
        return 1;
    }
    ShowWindow(hwnd, opts.screenshot.empty() ? SW_SHOWDEFAULT : SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    ist::gui::setup_style(scale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    int rc = 0;
    opts.open_file = [hwnd] { return pick_firmware(hwnd); };
    {
        ist::gui::App app(opts);
        bool done = false;
        while (!done) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_QUIT) done = true;
            }
            if (done || app.want_quit()) break;
            if (g_occluded && g_swap->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
                Sleep(10);
                continue;
            }
            g_occluded = false;
            if (g_resize_w != 0 && g_resize_h != 0) {
                release_rtv();
                g_swap->ResizeBuffers(0, g_resize_w, g_resize_h, DXGI_FORMAT_UNKNOWN, 0);
                g_resize_w = g_resize_h = 0;
                create_rtv();
            }
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            const float clear[4] = {0.08f, 0.09f, 0.10f, 1.0f};
            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_rtv, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (app.screenshot_due()) {
                std::string why;
                bool ok = save_bmp(app.screenshot_path(), why);
                app.screenshot_done(ok, why);
                if (!ok) rc = 1;
            }
            HRESULT hr = g_swap->Present(1, 0);
            g_occluded = hr == DXGI_STATUS_OCCLUDED;
        }
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_device();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return rc;
}
