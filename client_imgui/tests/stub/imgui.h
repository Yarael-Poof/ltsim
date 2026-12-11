// Declaration-only stand-in for Dear ImGui (subset used by ltsim), for syntax checks
// on machines without the real headers. Signatures follow imgui 1.91/1.92 docking.
#pragma once
#include <cfloat>
#include <cstddef>
#include <cstdint>
#define IM_ARRAYSIZE(a) ((int)(sizeof(a) / sizeof(*(a))))
#define IMGUI_IMPL_API
struct ImVec2 { float x = 0, y = 0; constexpr ImVec2() {} constexpr ImVec2(float a, float b) : x(a), y(b) {} };
struct ImVec4 { float x = 0, y = 0, z = 0, w = 0; constexpr ImVec4() {} constexpr ImVec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
typedef unsigned int ImGuiID;
typedef int ImGuiWindowFlags, ImGuiChildFlags, ImGuiTableFlags, ImGuiTableColumnFlags, ImGuiSelectableFlags,
    ImGuiInputTextFlags, ImGuiTabBarFlags, ImGuiDockNodeFlags, ImGuiCond, ImGuiKeyChord, ImGuiStyleVar, ImGuiDir,
    ImGuiConfigFlags, ImGuiSortDirection;
enum ImGuiKey : int { ImGuiKey_O = 560, ImGuiMod_Ctrl = 1 << 12 };
enum { ImGuiWindowFlags_NoTitleBar = 1, ImGuiWindowFlags_NoResize = 2, ImGuiWindowFlags_NoMove = 4,
       ImGuiWindowFlags_NoCollapse = 32, ImGuiWindowFlags_NoSavedSettings = 256, ImGuiWindowFlags_NoBackground = 128,
       ImGuiWindowFlags_NoFocusOnAppearing = 4096, ImGuiWindowFlags_NoBringToFrontOnFocus = 8192,
       ImGuiWindowFlags_NoNavFocus = 1 << 17, ImGuiWindowFlags_NoNav = 3 << 16, ImGuiWindowFlags_NoDecoration = 43,
       ImGuiWindowFlags_NoDocking = 1 << 19 };
enum { ImGuiChildFlags_Borders = 1, ImGuiChildFlags_ResizeX = 4 };
enum { ImGuiTableFlags_Resizable = 1, ImGuiTableFlags_Hideable = 4, ImGuiTableFlags_Sortable = 8,
       ImGuiTableFlags_RowBg = 64, ImGuiTableFlags_BordersInnerH = 128, ImGuiTableFlags_BordersInnerV = 512,
       ImGuiTableFlags_SizingFixedFit = 1 << 13, ImGuiTableFlags_SizingStretchProp = 3 << 13,
       ImGuiTableFlags_ScrollX = 1 << 24, ImGuiTableFlags_ScrollY = 1 << 25 };
enum { ImGuiTableColumnFlags_DefaultSort = 8, ImGuiTableColumnFlags_WidthStretch = 16, ImGuiTableColumnFlags_WidthFixed = 32 };
enum { ImGuiSelectableFlags_SpanAllColumns = 2, ImGuiSelectableFlags_AllowOverlap = 16 };
enum { ImGuiInputTextFlags_EnterReturnsTrue = 32, ImGuiInputTextFlags_ReadOnly = 1 << 14 };
enum { ImGuiTabBarFlags_FittingPolicyScroll = 1 << 7 };
typedef int ImGuiTabItemFlags;
enum { ImGuiTabItemFlags_SetSelected = 2 };
enum { ImGuiDockNodeFlags_DockSpace = 1 << 10 };
enum { ImGuiCond_FirstUseEver = 4 };
enum { ImGuiCol_PlotHistogram = 42 };
enum { ImGuiStyleVar_WindowPadding = 2, ImGuiStyleVar_WindowBorderSize = 4 };
enum { ImGuiDir_Left = 0, ImGuiDir_Right = 1, ImGuiDir_Up = 2, ImGuiDir_Down = 3 };
enum { ImGuiSortDirection_None = 0, ImGuiSortDirection_Ascending = 1, ImGuiSortDirection_Descending = 2 };
struct ImGuiTableColumnSortSpecs { ImGuiID ColumnUserID; short ColumnIndex; short SortOrder; ImGuiSortDirection SortDirection; };
struct ImGuiTableSortSpecs { const ImGuiTableColumnSortSpecs* Specs; int SpecsCount; bool SpecsDirty; };
struct ImGuiViewport { ImGuiID ID; ImVec2 Pos, Size, WorkPos, WorkSize; };
struct ImGuiStyle { ImVec2 FramePadding, ItemSpacing, ItemInnerSpacing; float WindowRounding, FrameRounding, TabRounding; void ScaleAllSizes(float); };
struct ImGuiIO { bool KeyCtrl, KeyShift; ImGuiConfigFlags ConfigFlags; const char* IniFilename; float MouseWheel; ImVec2 MouseDelta, MousePos; };
typedef unsigned int ImU32;
typedef int ImDrawFlags, ImGuiButtonFlags, ImGuiMouseButton;
#define IM_COL32(R, G, B, A) (((ImU32)(A) << 24) | ((ImU32)(B) << 16) | ((ImU32)(G) << 8) | ((ImU32)(R)))
enum { ImDrawFlags_Closed = 1 };
enum { ImGuiButtonFlags_MouseButtonLeft = 1, ImGuiButtonFlags_MouseButtonRight = 2, ImGuiButtonFlags_MouseButtonMiddle = 4 };
enum { ImGuiMouseButton_Left = 0, ImGuiMouseButton_Right = 1, ImGuiMouseButton_Middle = 2 };
struct ImFont { ImVec2 CalcTextSizeA(float size, float max_width, float wrap_width, const char* text_begin, const char* text_end = nullptr, const char** remaining = nullptr); };
struct ImDrawList {
    void PushClipRect(const ImVec2& a, const ImVec2& b, bool intersect = false); void PopClipRect();
    void AddLine(const ImVec2& a, const ImVec2& b, ImU32 col, float th = 1.0f);
    void AddRect(const ImVec2& a, const ImVec2& b, ImU32 col, float rounding = 0.0f, ImDrawFlags f = 0, float th = 1.0f);
    void AddRectFilled(const ImVec2& a, const ImVec2& b, ImU32 col, float rounding = 0.0f, ImDrawFlags f = 0);
    void AddCircleFilled(const ImVec2& c, float r, ImU32 col, int segs = 0);
    void AddPolyline(const ImVec2* pts, int n, ImU32 col, ImDrawFlags f, float th);
    void AddText(const ImVec2& pos, ImU32 col, const char* b, const char* e = nullptr);
    void AddText(ImFont* font, float size, const ImVec2& pos, ImU32 col, const char* b, const char* e = nullptr, float wrap = 0.0f, const ImVec4* clip = nullptr);
};
struct ImGuiListClipper { int DisplayStart, DisplayEnd; void Begin(int items, float h = -1.0f); bool Step(); };
namespace ImGui {
ImGuiIO& GetIO(); ImGuiStyle& GetStyle();
bool Begin(const char* name, bool* p_open = nullptr, ImGuiWindowFlags flags = 0); void End();
bool BeginChild(const char* id, const ImVec2& size = ImVec2(0, 0), ImGuiChildFlags cf = 0, ImGuiWindowFlags wf = 0); void EndChild();
const ImGuiViewport* GetMainViewport();
void SetNextWindowPos(const ImVec2& pos, ImGuiCond c = 0, const ImVec2& pivot = ImVec2(0, 0));
void SetNextWindowSize(const ImVec2& size, ImGuiCond c = 0); void SetNextWindowViewport(ImGuiID id);
ImVec2 GetWindowPos(); float GetWindowWidth(); ImVec2 GetContentRegionAvail(); ImVec2 GetCursorScreenPos();
ImVec2 GetItemRectMax(); ImVec2 CalcTextSize(const char* text, const char* end = nullptr, bool hide = false, float wrap = -1.0f);
float GetFontSize(); float GetFrameHeight(); float GetFrameHeightWithSpacing();
void PushStyleVar(ImGuiStyleVar idx, float v); void PushStyleVar(ImGuiStyleVar idx, const ImVec2& v); void PopStyleVar(int count = 1);
void PushID(const char* s); void PushID(int i); void PopID(); ImGuiID GetID(const char* s);
ImGuiID DockSpace(ImGuiID id, const ImVec2& size = ImVec2(0, 0), ImGuiDockNodeFlags flags = 0, const void* wc = nullptr);
void TextUnformatted(const char* t, const char* end = nullptr); void Text(const char* fmt, ...);
void TextColored(const ImVec4& c, const char* fmt, ...); void TextDisabled(const char* fmt, ...); void TextWrapped(const char* fmt, ...);
void SeparatorText(const char* label); void Separator(); void SameLine(float off = 0.0f, float spacing = -1.0f);
void NewLine(); void Spacing(); void Indent(float w = 0.0f); void Unindent(float w = 0.0f); void AlignTextToFramePadding();
bool Button(const char* label, const ImVec2& size = ImVec2(0, 0)); bool SmallButton(const char* label); bool ArrowButton(const char* id, ImGuiDir dir);
bool Checkbox(const char* label, bool* v); bool RadioButton(const char* label, int* v, int v_button);
void ProgressBar(float fraction, const ImVec2& size = ImVec2(-FLT_MIN, 0), const char* overlay = nullptr);
bool Combo(const char* label, int* cur, const char* const items[], int count, int max_h = -1);
bool Combo(const char* label, int* cur, const char* (*getter)(void* user_data, int idx), void* user_data, int count, int max_h = -1);
bool InputInt(const char* label, int* v, int step = 1, int step_fast = 100, int flags = 0);
bool InputDouble(const char* label, double* v, double step = 0.0, double step_fast = 0.0, const char* format = "%.6f", int flags = 0);
void SetNextItemWidth(float w); void SetKeyboardFocusHere(int offset = 0);
bool IsItemHovered(int flags = 0); bool IsItemDeactivatedAfterEdit(); void SetTooltip(const char* fmt, ...);
bool IsKeyChordPressed(ImGuiKeyChord chord);
bool CollapsingHeader(const char* label, int flags = 0);
bool BeginTabBar(const char* id, ImGuiTabBarFlags f = 0); void EndTabBar(); bool BeginTabItem(const char* label, bool* p_open = nullptr, int f = 0); void EndTabItem();
bool BeginTable(const char* id, int cols, ImGuiTableFlags f = 0, const ImVec2& outer = ImVec2(0, 0), float inner_w = 0.0f); void EndTable();
void TableSetupColumn(const char* label, ImGuiTableColumnFlags f = 0, float init_w = 0.0f, ImGuiID uid = 0);
void TableSetupScrollFreeze(int cols, int rows); void TableHeadersRow(); void TableNextRow(int f = 0, float h = 0.0f); bool TableNextColumn();
ImGuiTableSortSpecs* TableGetSortSpecs();
bool Selectable(const char* label, bool selected = false, ImGuiSelectableFlags f = 0, const ImVec2& size = ImVec2(0, 0));
bool BeginPopupContextItem(const char* id = nullptr, int flags = 1); bool BeginPopup(const char* id, ImGuiWindowFlags f = 0);
void OpenPopup(const char* id, int flags = 0); void CloseCurrentPopup(); void EndPopup();
bool BeginMainMenuBar(); void EndMainMenuBar(); bool BeginMenu(const char* label, bool enabled = true); void EndMenu();
bool MenuItem(const char* label, const char* shortcut = nullptr, bool selected = false, bool enabled = true);
void BeginDisabled(bool disabled = true); void EndDisabled();
void PushStyleColor(int idx, const ImVec4& col); void PopStyleColor(int count = 1);
const char* GetClipboardText(); void SetClipboardText(const char* text);
bool InvisibleButton(const char* id, const ImVec2& size, ImGuiButtonFlags flags = 0); bool IsItemActive();
bool IsMouseDragging(ImGuiMouseButton b, float lock = -1.0f); bool IsMouseClicked(ImGuiMouseButton b, bool repeat = false);
bool IsMouseDoubleClicked(ImGuiMouseButton b); ImDrawList* GetWindowDrawList(); ImFont* GetFont();
double GetTime(); void SetWindowFocus(const char* name);
}
