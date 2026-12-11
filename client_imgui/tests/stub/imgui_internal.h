#pragma once
#include "imgui.h"
struct ImGuiDockNode;
namespace ImGui {
ImGuiDockNode* DockBuilderGetNode(ImGuiID id); void DockBuilderRemoveNode(ImGuiID id);
ImGuiID DockBuilderAddNode(ImGuiID id = 0, ImGuiDockNodeFlags flags = 0); void DockBuilderSetNodeSize(ImGuiID id, ImVec2 size);
ImGuiID DockBuilderSplitNode(ImGuiID id, ImGuiDir dir, float ratio, ImGuiID* out_at_dir, ImGuiID* out_opposite);
void DockBuilderDockWindow(const char* name, ImGuiID id); void DockBuilderFinish(ImGuiID id);
}
