#pragma once
#include <string>
#include "../../imgui.h"
namespace ImGui {
bool InputText(const char* label, std::string* str, ImGuiInputTextFlags flags = 0, void* cb = nullptr, void* ud = nullptr);
bool InputTextMultiline(const char* label, std::string* str, const ImVec2& size = ImVec2(0, 0), ImGuiInputTextFlags flags = 0, void* cb = nullptr, void* ud = nullptr);
bool InputTextWithHint(const char* label, const char* hint, std::string* str, ImGuiInputTextFlags flags = 0, void* cb = nullptr, void* ud = nullptr);
}
