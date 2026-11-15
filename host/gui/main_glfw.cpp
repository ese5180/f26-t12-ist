// istgui on Linux and macOS: a GLFW window drawn with OpenGL 3.
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#define GL_SILENCE_DEPRECATION
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "ui.hpp"

namespace {

// The framebuffer as a 24-bit BMP.
bool save_bmp(const std::string& path, int w, int h, std::string& why) {
    std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());  // bottom row first, as BMP wants
    int row = (w * 3 + 3) & ~3;
    std::vector<unsigned char> px(static_cast<size_t>(row) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
                px[static_cast<size_t>(y) * row + x * 3 + c] = rgb[(static_cast<size_t>(y) * w + x) * 3 + (2 - c)];
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        why = "cannot write " + path;
        return false;
    }
    auto u16 = [&](unsigned v) { f.put(static_cast<char>(v & 255)).put(static_cast<char>(v >> 8)); };
    auto u32 = [&](unsigned v) { u16(v & 0xffff); u16(v >> 16); };
    unsigned off = 14 + 40;
    f.write("BM", 2);
    u32(off + static_cast<unsigned>(px.size()));
    u32(0);
    u32(off);
    u32(40);
    u32(static_cast<unsigned>(w));
    u32(static_cast<unsigned>(h));
    u16(1);
    u16(24);
    for (int i = 0; i < 6; ++i) u32(0);
    f.write(reinterpret_cast<const char*>(px.data()), static_cast<std::streamsize>(px.size()));
    return static_cast<bool>(f);
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    ist::gui::GuiOptions opts;
    try {
        opts = ist::gui::parse_gui_args(args);
    } catch (const ist::UsageError& e) {
        std::fprintf(stderr, "%s\nistgui: error: %s\n", e.usage.c_str(), e.what());
        return 2;
    }
    if (opts.help) {
        std::fputs(ist::gui::gui_usage().c_str(), stdout);
        return 0;
    }
    ist::install_interrupt_handler();

    glfwSetErrorCallback([](int code, const char* text) { std::fprintf(stderr, "GLFW error %d: %s\n", code, text); });
    if (!glfwInit()) return 1;
#if defined(__APPLE__)
    const char* glsl = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    const char* glsl = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
    float scale = 1;
    if (opts.screenshot.empty()) {
        if (GLFWmonitor* m = glfwGetPrimaryMonitor()) {
            float sx = 1, sy = 1;
            glfwGetMonitorContentScale(m, &sx, &sy);
            if (sx > 0) scale = sx;
        }
    }
    GLFWwindow* win = glfwCreateWindow(static_cast<int>(1600 * scale), static_cast<int>(960 * scale),
                                       "istgui - ist hub, anchors and tags", nullptr, nullptr);
    if (!win) {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    ist::gui::setup_style(scale);
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init(glsl);

    int rc = 0;
    {
        ist::gui::App app(opts);
        while (!glfwWindowShouldClose(win) && !app.want_quit()) {
            glfwPollEvents();
            if (glfwGetWindowAttrib(win, GLFW_ICONIFIED)) {
                ImGui_ImplGlfw_Sleep(10);
                continue;
            }
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            int fw, fh;
            glfwGetFramebufferSize(win, &fw, &fh);
            glViewport(0, 0, fw, fh);
            glClearColor(0.08f, 0.09f, 0.10f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if (app.screenshot_due()) {
                std::string why;
                bool ok = save_bmp(app.screenshot_path(), fw, fh, why);
                app.screenshot_done(ok, why);
                if (!ok) rc = 1;
            }
            glfwSwapBuffers(win);
        }
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return rc;
}
