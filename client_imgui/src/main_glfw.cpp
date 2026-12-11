// GLFW + OpenGL 3 host for Linux/macOS. Used for CI-style screenshots under Xvfb:
//
//   xvfb-run -s "-screen 0 1600x1000x24" ./ltsim_client_glfw --size 1600x1000 \
//       --script "server:http://127.0.0.1:8765; open:rc2.asc; wait:schematic; screenshot:a.png; quit"
//
// The Windows build (main_win32.cpp) is the main client; this host shares all UI code.
#include <GLFW/glfw3.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/png.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "implot.h"

static std::vector<std::string> g_dropped;

static void onDrop(GLFWwindow*, int n, const char** paths) {
    for (int i = 0; i < n; ++i) g_dropped.emplace_back(paths[i]);
}

int main(int argc, char** argv) {
    int width = 1600, height = 1000;
    float scale = 1.0f;
    std::string script, server;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--size") std::sscanf(val().c_str(), "%dx%d", &width, &height);
        else if (a == "--scale") scale = float(std::atof(val().c_str()));
        else if (a == "--script") script = val();
        else if (a == "--server") server = val();
        else {
            std::fprintf(stderr, "usage: %s [--size WxH] [--scale F] [--server URL] [--script \"cmd;cmd;...\"]\n", argv[0]);
            return 2;
        }
    }

    if (!server.empty()) script = "server:" + server + (script.empty() ? "" : ";" + script);
    glfwSetErrorCallback([](int e, const char* d) { std::fprintf(stderr, "GLFW error %d: %s\n", e, d); });
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    GLFWwindow* win = glfwCreateWindow(width, height, "ltsim - LTspice remote simulation", nullptr, nullptr);
    if (!win) return 1;
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);
    glfwSetDropCallback(win, onDrop);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    if (!script.empty()) io.IniFilename = nullptr;  // scripted runs always use the default layout

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4;
    style.FrameRounding = 3;
    style.TabRounding = 3;
    style.ScaleAllSizes(scale);
    const char* fonts[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                           "/System/Library/Fonts/Supplemental/Arial.ttf"};
    bool fontOk = false;
    for (const char* f : fonts)
        if (FILE* fp = std::fopen(f, "rb")) {
            std::fclose(fp);
            fontOk = io.Fonts->AddFontFromFileTTF(f, 15.0f * scale) != nullptr;
            if (fontOk) break;
        }
    if (!fontOk) io.Fonts->AddFontDefault();

    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    int code = 0;
    {
        App app(script.empty());
        if (!script.empty()) app.runScript(script);
        while (!glfwWindowShouldClose(win) && !app.wantQuit()) {
            if (app.scripting()) glfwPollEvents();
            else glfwWaitEventsTimeout(0.05);
            if (!g_dropped.empty()) {
                app.onFilesDropped(g_dropped);
                g_dropped.clear();
            }
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            int fw, fh;
            glfwGetFramebufferSize(win, &fw, &fh);
            glViewport(0, 0, fw, fh);
            glClearColor(0.10f, 0.10f, 0.11f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

            std::string shot = app.takeScreenshotRequest();
            if (!shot.empty()) {
                std::vector<unsigned char> px(size_t(fw) * size_t(fh) * 4), flipped(px.size());
                glPixelStorei(GL_PACK_ALIGNMENT, 1);
                glReadBuffer(GL_BACK);
                glReadPixels(0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                for (int y = 0; y < fh; ++y)  // OpenGL rows are bottom-up
                    std::memcpy(&flipped[size_t(y) * size_t(fw) * 4], &px[size_t(fh - 1 - y) * size_t(fw) * 4], size_t(fw) * 4);
                for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
                if (writePng(shot, fw, fh, flipped.data())) std::printf("[screenshot] %s (%dx%d)\n", shot.c_str(), fw, fh);
                else std::fprintf(stderr, "[screenshot] cannot write %s\n", shot.c_str());
                std::fflush(stdout);
            }
            glfwSwapBuffers(win);
        }
        code = app.exitCode();
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return code;
}
