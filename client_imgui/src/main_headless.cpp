// Headless host: runs the UI with no window or GPU, rasterising ImGui's triangles in
// software when a screenshot is requested. For scripted screenshots / smoke tests:
//
//   ./ltsim_client_headless --size 1600x1000 --server http://127.0.0.1:8765
//       --script "wait:connected; open:rc2.asc; wait:schematic; screenshot:a.png; quit"
//
// Accurate enough for documentation (same draw lists the GPU backends receive),
// but not pixel-identical to DirectX/OpenGL (nearest texture sampling, no gamma).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "app/app.h"
#include "core/png.h"
#include "imgui.h"
#include "implot.h"

namespace {

struct Tex {
    int w = 0, h = 0;
    std::vector<unsigned char> rgba;
};
std::map<ImTextureID, Tex> g_tex;
ImTextureID g_nextId = 1;

void uploadTexture(ImTextureData* t) {
    Tex& d = g_tex[t->GetTexID()];
    d.w = t->Width;
    d.h = t->Height;
    d.rgba.resize(size_t(d.w) * size_t(d.h) * 4);
    const unsigned char* src = static_cast<const unsigned char*>(t->GetPixels());
    if (t->Format == ImTextureFormat_RGBA32) {
        std::memcpy(d.rgba.data(), src, d.rgba.size());
    } else {  // Alpha8
        for (size_t i = 0; i < size_t(d.w) * size_t(d.h); ++i) {
            d.rgba[i * 4 + 0] = d.rgba[i * 4 + 1] = d.rgba[i * 4 + 2] = 255;
            d.rgba[i * 4 + 3] = src[i];
        }
    }
}

void handleTextures(ImDrawData* dd) {
    if (!dd->Textures) return;
    for (ImTextureData* t : *dd->Textures) {
        if (t->Status == ImTextureStatus_WantCreate) {
            t->SetTexID(g_nextId++);
            uploadTexture(t);
            t->SetStatus(ImTextureStatus_OK);
        } else if (t->Status == ImTextureStatus_WantUpdates) {
            uploadTexture(t);  // small atlases: just copy everything
            t->SetStatus(ImTextureStatus_OK);
        } else if (t->Status == ImTextureStatus_WantDestroy && t->UnusedFrames > 0) {
            g_tex.erase(t->GetTexID());
            t->SetTexID(ImTextureID_Invalid);
            t->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

struct Fb {
    int w, h;
    std::vector<float> px;  // RGB, linear 0..1
};

inline float edge(float ax, float ay, float bx, float by, float px, float py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

void rasterize(Fb& fb, const ImDrawData* dd) {
    for (const ImDrawList* cl : dd->CmdLists) {
        const ImDrawVert* vb = cl->VtxBuffer.Data;
        const ImDrawIdx* ib = cl->IdxBuffer.Data;
        for (const ImDrawCmd& cmd : cl->CmdBuffer) {
            if (cmd.UserCallback) continue;
            const Tex* tex = nullptr;
            auto it = g_tex.find(cmd.GetTexID());
            if (it != g_tex.end()) tex = &it->second;
            int cx0 = std::max(0, int(cmd.ClipRect.x - dd->DisplayPos.x));
            int cy0 = std::max(0, int(cmd.ClipRect.y - dd->DisplayPos.y));
            int cx1 = std::min(fb.w, int(std::ceil(cmd.ClipRect.z - dd->DisplayPos.x)));
            int cy1 = std::min(fb.h, int(std::ceil(cmd.ClipRect.w - dd->DisplayPos.y)));
            if (cx0 >= cx1 || cy0 >= cy1) continue;
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; ++k) v[k] = &vb[cmd.VtxOffset + ib[cmd.IdxOffset + i + unsigned(k)]];
                float x0 = v[0]->pos.x - dd->DisplayPos.x, y0 = v[0]->pos.y - dd->DisplayPos.y;
                float x1 = v[1]->pos.x - dd->DisplayPos.x, y1 = v[1]->pos.y - dd->DisplayPos.y;
                float x2 = v[2]->pos.x - dd->DisplayPos.x, y2 = v[2]->pos.y - dd->DisplayPos.y;
                float area = edge(x0, y0, x1, y1, x2, y2);
                if (std::fabs(area) < 1e-6f) continue;
                int bx0 = std::max(cx0, int(std::floor(std::min({x0, x1, x2}))));
                int by0 = std::max(cy0, int(std::floor(std::min({y0, y1, y2}))));
                int bx1 = std::min(cx1, int(std::ceil(std::max({x0, x1, x2}))));
                int by1 = std::min(cy1, int(std::ceil(std::max({y0, y1, y2}))));
                float col[3][4];
                for (int k = 0; k < 3; ++k)
                    for (int c = 0; c < 4; ++c) col[k][c] = float((v[k]->col >> (8 * c)) & 0xFF) / 255.0f;
                for (int py = by0; py < by1; ++py) {
                    for (int px = bx0; px < bx1; ++px) {
                        float sx = px + 0.5f, sy = py + 0.5f;
                        float w0 = edge(x1, y1, x2, y2, sx, sy) / area;
                        float w1 = edge(x2, y2, x0, y0, sx, sy) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                        float r = w0 * col[0][0] + w1 * col[1][0] + w2 * col[2][0];
                        float g = w0 * col[0][1] + w1 * col[1][1] + w2 * col[2][1];
                        float b = w0 * col[0][2] + w1 * col[1][2] + w2 * col[2][2];
                        float a = w0 * col[0][3] + w1 * col[1][3] + w2 * col[2][3];
                        if (tex && tex->w > 0) {
                            float u = w0 * v[0]->uv.x + w1 * v[1]->uv.x + w2 * v[2]->uv.x;
                            float vv = w0 * v[0]->uv.y + w1 * v[1]->uv.y + w2 * v[2]->uv.y;
                            int tx = std::clamp(int(u * tex->w), 0, tex->w - 1);
                            int ty = std::clamp(int(vv * tex->h), 0, tex->h - 1);
                            const unsigned char* t = &tex->rgba[(size_t(ty) * size_t(tex->w) + size_t(tx)) * 4];
                            r *= t[0] / 255.0f;
                            g *= t[1] / 255.0f;
                            b *= t[2] / 255.0f;
                            a *= t[3] / 255.0f;
                        }
                        if (a <= 0.0f) continue;
                        float* d = &fb.px[(size_t(py) * size_t(fb.w) + size_t(px)) * 3];
                        d[0] = d[0] * (1 - a) + r * a;
                        d[1] = d[1] * (1 - a) + g * a;
                        d[2] = d[2] * (1 - a) + b * a;
                    }
                }
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    int width = 1600, height = 1000;
    std::string script, server;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--size") std::sscanf(val().c_str(), "%dx%d", &width, &height);
        else if (a == "--script") script = val();
        else if (a == "--server") server = val();
        else {
            std::fprintf(stderr, "usage: %s [--size WxH] [--server URL] --script \"cmd;cmd;...\"\n", argv[0]);
            return 2;
        }
    }
    if (script.empty()) {
        std::fprintf(stderr, "headless mode needs --script (it has no window)\n");
        return 2;
    }

    if (!server.empty()) script = "server:" + server + (script.empty() ? "" : ";" + script);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.BackendPlatformName = io.BackendRendererName = "ltsim_headless";
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(float(width), float(height));
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4;
    style.FrameRounding = 3;
    style.TabRounding = 3;
    const char* fonts[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                           "C:\\Windows\\Fonts\\segoeui.ttf"};
    bool fontOk = false;
    for (const char* f : fonts)
        if (FILE* fp = std::fopen(f, "rb")) {
            std::fclose(fp);
            if ((fontOk = io.Fonts->AddFontFromFileTTF(f, 15.0f) != nullptr)) break;
        }
    if (!fontOk) io.Fonts->AddFontDefault();

    int code = 0;
    {
        App app(false);
        app.runScript(script);
        auto last = std::chrono::steady_clock::now();
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        while (!app.wantQuit()) {
            auto now = std::chrono::steady_clock::now();
            io.DeltaTime = std::max(1e-4f, std::chrono::duration<float>(now - last).count());
            last = now;
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            ImDrawData* dd = ImGui::GetDrawData();
            handleTextures(dd);
            std::string shot = app.takeScreenshotRequest();
            if (!shot.empty()) {
                Fb fb{width, height, std::vector<float>(size_t(width) * size_t(height) * 3)};
                for (size_t i = 0; i < fb.px.size(); i += 3) {
                    fb.px[i] = 0.10f;
                    fb.px[i + 1] = 0.10f;
                    fb.px[i + 2] = 0.11f;
                }
                rasterize(fb, dd);
                std::vector<unsigned char> out(size_t(width) * size_t(height) * 4);
                for (size_t i = 0, j = 0; i < fb.px.size(); i += 3, j += 4) {
                    for (int c = 0; c < 3; ++c) out[j + size_t(c)] = (unsigned char)std::clamp(int(fb.px[i + size_t(c)] * 255.0f + 0.5f), 0, 255);
                    out[j + 3] = 255;
                }
                if (writePng(shot, width, height, out.data())) std::printf("[screenshot] %s (%dx%d)\n", shot.c_str(), width, height);
                else std::fprintf(stderr, "[screenshot] cannot write %s\n", shot.c_str());
                std::fflush(stdout);
            }
            if (!app.scripting() && !app.wantQuit()) {
                std::fprintf(stderr, "[headless] script ended without 'quit'\n");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        code = app.exitCode();
    }
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    return code;
}
