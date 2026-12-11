#pragma once
#include "imgui.h"
typedef int ImPlotFlags, ImPlotAxisFlags, ImPlotSubplotFlags, ImPlotLineFlags, ImPlotScatterFlags, ImPlotLocation, ImPlotScale;
enum ImAxis_ { ImAxis_X1 = 0, ImAxis_X2, ImAxis_X3, ImAxis_Y1, ImAxis_Y2, ImAxis_Y3 };
typedef int ImAxis;
enum { ImPlotAxisFlags_AutoFit = 1 << 11, ImPlotAxisFlags_Opposite = 1 << 7, ImPlotAxisFlags_NoGridLines = 1 << 2,
       ImPlotAxisFlags_AuxDefault = (1 << 2) | (1 << 7) };
enum { ImPlotSubplotFlags_LinkAllX = 1 << 8 };
enum { ImPlotLineFlags_SkipNaN = 1 << 12 };
enum { ImPlotLocation_NorthEast = 9 };
enum { ImPlotScale_Linear = 0, ImPlotScale_Time, ImPlotScale_Log10, ImPlotScale_SymLog };
typedef int (*ImPlotFormatter)(double value, char* buff, int size, void* user_data);
enum { ImPlotProp_Marker = 6, ImPlotProp_MarkerSize = 7, ImPlotProp_Flags = 16 };
enum { ImPlotMarker_Circle = 0 };
struct ImPlotSpec { ImPlotSpec() {} template <typename... Args> ImPlotSpec(Args... args) { static_assert(sizeof...(Args) % 2 == 0, "pairs"); ((void)args, ...); } };
struct ImPlotStyle { ImVec2 FitPadding; };
namespace ImPlot {
ImPlotStyle& GetStyle();
bool BeginPlot(const char* title, const ImVec2& size = ImVec2(-1, 0), ImPlotFlags flags = 0); void EndPlot();
bool BeginSubplots(const char* title, int rows, int cols, const ImVec2& size, ImPlotSubplotFlags flags = 0, float* row_ratios = nullptr, float* col_ratios = nullptr);
void EndSubplots();
void SetupAxis(ImAxis axis, const char* label = nullptr, ImPlotAxisFlags flags = 0);
void SetupAxisFormat(ImAxis axis, ImPlotFormatter formatter, void* data = nullptr);
void SetupAxisScale(ImAxis axis, ImPlotScale scale);
void SetupAxes(const char* x_label, const char* y_label, ImPlotAxisFlags x_flags = 0, ImPlotAxisFlags y_flags = 0);
void SetupLegend(ImPlotLocation location, int flags = 0);
void SetAxes(ImAxis x_axis, ImAxis y_axis);
void SetNextAxesToFit();
template <typename T> void PlotLine(const char* label, const T* xs, const T* ys, int count, const ImPlotSpec& spec = ImPlotSpec());
}
