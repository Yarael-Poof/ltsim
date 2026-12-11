// Frame entry, dock layout, menu bar, status line and text viewer windows.
#include <algorithm>
#include <cstdint>
#include <cstdio>

#include "app.h"
#include "imgui.h"
#include "imgui_internal.h"  // DockBuilder
#include "misc/cpp/imgui_stdlib.h"
#include "platform.h"
#include "../core/util.h"

static const char* kWinNewJob = "New Job";
static const char* kWinQueue = "Queue";
static const char* kWinResults = "Results";
static const char* kWinWaves = "Waveforms";
static const char* kWinSweep = "Sweep Plot";
static const char* kWinSchematic = "Schematic";

void App::frame() {
    runPosted();
    scriptTick();
    drawDockspace();
    drawSchematic();
    drawNewJob();
    drawQueue();
    drawResults();
    drawWaveforms();
    drawSweepPlot();
    drawTextWindows();
    firstFrame_ = false;
}

void App::drawDockspace() {
    drawMenuBar();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    // leave room for the status line at the bottom
    float statusH = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, vp->WorkSize.y - statusH));
    ImGui::SetNextWindowViewport(vp->ID);
    ImGuiWindowFlags hostFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                 ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoDocking;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##host", nullptr, hostFlags);
    ImGui::PopStyleVar(2);
    ImGuiID dockId = ImGui::GetID("MainDock");
    if (firstFrame_ && ImGui::DockBuilderGetNode(dockId) == nullptr) {
        // default layout: New Job | (Queue over Results) | (Schematic over Waveforms/Sweep Plot)
        ImGui::DockBuilderRemoveNode(dockId);
        ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockId, ImVec2(vp->WorkSize.x, vp->WorkSize.y - statusH));
        ImGuiID left, rest, mid, right, midTop, midBot, rightTop, rightBot;
        ImGui::DockBuilderSplitNode(dockId, ImGuiDir_Left, 0.28f, &left, &rest);
        ImGui::DockBuilderSplitNode(rest, ImGuiDir_Left, 0.42f, &mid, &right);
        ImGui::DockBuilderSplitNode(mid, ImGuiDir_Up, 0.38f, &midTop, &midBot);
        ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.45f, &rightTop, &rightBot);
        ImGui::DockBuilderDockWindow(kWinNewJob, left);
        ImGui::DockBuilderDockWindow(kWinQueue, midTop);
        ImGui::DockBuilderDockWindow(kWinResults, midBot);
        ImGui::DockBuilderDockWindow(kWinSchematic, rightTop);
        ImGui::DockBuilderDockWindow(kWinWaves, rightBot);
        ImGui::DockBuilderDockWindow(kWinSweep, rightBot);
        ImGui::DockBuilderFinish(dockId);
        focusWavesIn_ = 2;  // windows exist after one frame; then bring Waveforms to the front of its tab bar
    }
    ImGui::DockSpace(dockId, ImVec2(0, 0));
    ImGui::End();
    if (focusWavesIn_ > 0 && --focusWavesIn_ == 0) ImGui::SetWindowFocus(kWinWaves);

    // status line
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + vp->WorkSize.y - statusH));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, statusH));
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetStyle().FramePadding.x, 0));
    ImGui::Begin("##status", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar();
    ImGui::AlignTextToFramePadding();
    if (statusError_) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", status_.c_str());
    else ImGui::TextUnformatted(status_.c_str());
    ImGui::End();
}

void App::drawMenuBar() {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open schematic...", "Ctrl+O")) {
            if (auto p = platform::openFileDialog("Open schematic", {{"LTspice", "*.asc;*.net;*.cir"}}, lastDir_))
                openSchematic(*p);
        }
        if (ImGui::MenuItem("Load job spec...")) {
            if (auto p = platform::openFileDialog("Load job spec", {{"Job spec", "*.json"}}, lastDir_))
                onFilesDropped({*p});
        }
        if (ImGui::MenuItem("Save job spec...")) {
            if (auto p = platform::saveFileDialog("Save job spec", jobName_.empty() ? "job.json" : jobName_ + ".json",
                                                  {{"Job spec", "*.json"}}, lastDir_)) {
                if (util::writeFile(*p, spec_.toJson().dump())) setStatus("saved " + *p);
                else setStatus("cannot write " + *p, true);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Reset layout")) {
            ImGui::DockBuilderRemoveNode(ImGui::GetID("MainDock"));
            firstFrame_ = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Settings")) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        if (ImGui::InputInt("Max points per trace", &maxPoints_, 1000, 10000)) {
            if (maxPoints_ < 500) maxPoints_ = 500;
            traceCache_.clear();
        }
        ImGui::TextDisabled("Long traces are decimated to this many points for display.\nUse File > Save .raw for full resolution.");
        ImGui::EndMenu();
    }

    // server box on the right side of the menu bar
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetFontSize() * 30);
    ImGui::TextUnformatted("Server");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13);
    bool enter = ImGui::InputText("##server", &urlEdit_, ImGuiInputTextFlags_EnterReturnsTrue);
    if (enter || (ImGui::IsItemDeactivatedAfterEdit() && urlEdit_ != serverUrl_)) setServer(urlEdit_);
    if (connected_) {
        ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1), "online");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("ltsim %s, %d workers\nLTspice: %s%s", health_.version.c_str(), health_.workers,
                              health_.ltspice.c_str(), health_.ltspiceFound ? "" : "\nWARNING: LTspice not found on server");
        if (!health_.ltspiceFound) ImGui::TextColored(ImVec4(1, 0.7f, 0.2f, 1), "(no LTspice!)");
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "offline");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", connMsg_.c_str());
    }
    ImGui::EndMainMenuBar();

    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) {
        if (auto p = platform::openFileDialog("Open schematic", {{"LTspice", "*.asc;*.net;*.cir"}}, lastDir_))
            openSchematic(*p);
    }
}

void App::drawTextWindows() {
    for (size_t i = 0; i < texts_.size(); ++i) {
        auto& w = *texts_[i];
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 45, ImGui::GetFontSize() * 30), ImGuiCond_FirstUseEver);
        std::string title = w.title + "###text" + std::to_string(reinterpret_cast<uintptr_t>(&w));
        if (ImGui::Begin(title.c_str(), &w.open)) {
            if (w.loading) {
                ImGui::TextDisabled("loading...");
            } else {
                if (ImGui::Button("Copy")) ImGui::SetClipboardText(w.text.c_str());
                ImGui::SameLine();
                if (ImGui::Button("Save as...")) {
                    if (auto p = platform::saveFileDialog("Save", "output.txt", {{"Text", "*.txt;*.log;*.net"}}, lastDir_))
                        util::writeFile(*p, w.text);
                }
                ImGui::InputTextMultiline("##t", &w.text, ImVec2(-FLT_MIN, -FLT_MIN), ImGuiInputTextFlags_ReadOnly);
            }
        }
        ImGui::End();
    }
    texts_.erase(std::remove_if(texts_.begin(), texts_.end(), [](const auto& w) { return !w->open; }), texts_.end());
}
