// "Waveforms" (ImPlot traces of selected runs) and "Sweep Plot" (.meas vs parameter).
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>

#include "app.h"
#include "imgui.h"
#include "implot.h"
#include "misc/cpp/imgui_stdlib.h"
#include "../core/util.h"

// 0.0015 -> "1.5m", 2e-6 -> "2µ". user_data = unit string.
static int engFormatter(double v, char* buf, int size, void* unit) {
    const char* u = unit ? static_cast<const char*>(unit) : "";
    if (v == 0 || !std::isfinite(v)) return std::snprintf(buf, size_t(size), "0%s", u);
    static const char* pre[] = {"f", "p", "n", "\xc2\xb5", "m", "", "k", "M", "G", "T"};
    int e = int(std::floor(std::log10(std::fabs(v)) / 3.0));
    e = std::max(-5, std::min(4, e));
    double m = v / std::pow(1000.0, e);
    return std::snprintf(buf, size_t(size), "%.4g%s%s", m, pre[e + 5], u);
}

static bool isCurrent(const std::string& type) { return type.find("current") != std::string::npos; }

static std::string runLabel(const RunInfo& r) {
    if (r.params.empty()) return "#" + std::to_string(r.index);
    std::string s;
    for (const auto& [k, v] : r.params) s += (s.empty() ? "" : ", ") + k + "=" + v;
    return s;
}

void App::drawWaveforms() {
    if (!ImGui::Begin("Waveforms")) { ImGui::End(); return; }
    if (!haveDetail_) {
        ImGui::TextDisabled("Select a job in the Queue.");
        ImGui::End();
        return;
    }
    int active = -1;
    for (int r : selRuns_)
        if (r >= 0 && r < int(detail_.runs.size()) && detail_.runs[size_t(r)].hasRaw) { active = r; break; }
    if (active < 0) {
        ImGui::TextDisabled("Select a finished run in Results.\nCtrl/Shift-click to overlay several runs.");
        ImGui::End();
        return;
    }
    requestSignals(active);
    requestTraces();

    // ---- signal list
    ImGui::BeginChild("##sigs", ImVec2(ImGui::GetFontSize() * 11, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "filter", &signalFilter_);
    if (ImGui::SmallButton("None")) selSignals_.clear();
    ImGui::SameLine();
    ImGui::TextDisabled("%zu sel.", selSignals_.size());
    std::string flt = util::lower(signalFilter_);
    for (const auto& s : signals_.signals) {
        if (!flt.empty() && util::lower(s.name).find(flt) == std::string::npos) continue;
        bool on = selSignals_.count(s.name) > 0;
        if (ImGui::Checkbox(s.name.c_str(), &on)) {
            if (on) selSignals_.insert(s.name);
            else selSignals_.erase(s.name);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", s.type.c_str());
    }
    if (signalsLoading_) ImGui::TextDisabled("loading...");
    ImGui::EndChild();
    ImGui::SameLine();

    // ---- plot
    ImGui::BeginChild("##plot");
    std::map<std::string, std::string> typeOf;
    for (const auto& s : signals_.signals) typeOf[s.name] = s.type;
    bool anyI = false, anyV = false;
    for (const auto& s : selSignals_) (isCurrent(typeOf[s]) ? anyI : anyV) = true;
    bool split = anyI && anyV;
    bool multi = selRuns_.size() > 1;
    bool cplx = signals_.isComplex;
    bool isTime = util::lower(signals_.axis) == "time";
    bool isFreq = util::lower(signals_.axis) == "frequency";
    static const char* unitS = "s";
    static const char* unitHz = "Hz";
    static const char* unitV = "V";
    static const char* unitA = "A";
    static const char* unitNone = "";
    void* xUnit = const_cast<char*>(isTime ? unitS : isFreq ? unitHz : unitNone);

    if (!traceLoading_.empty()) ImGui::TextDisabled("loading traces...");
    if (cplx) {
        ImGui::Checkbox("Phase", &bodePhase_);
        ImGui::SameLine();
    }
    ImGui::TextDisabled("%s, %d pts%s", signals_.plot.c_str(), signals_.nPoints,
                        signals_.steps.size() > 1 ? (", " + std::to_string(signals_.steps.size()) + " steps").c_str() : "");

    // Every (run, signal) pair that has data, split into .step segments.
    struct Line {
        std::string label;
        const RunTraces* rt;
        const TraceData* td;
        bool current;
    };
    std::vector<Line> lines;
    for (int run : selRuns_) {
        auto it = traceCache_.find(selJob_ + "|" + std::to_string(run));
        if (it == traceCache_.end() || run >= int(detail_.runs.size())) continue;
        for (const auto& s : selSignals_) {
            auto st = it->second.sig.find(s);
            if (st == it->second.sig.end()) continue;
            std::string label = multi ? s + " [" + runLabel(detail_.runs[size_t(run)]) + "]" : s;
            lines.push_back({label, &it->second, &st->second, isCurrent(typeOf[s])});
        }
    }
    auto segments = [&](const RunTraces& rt) {
        std::vector<std::pair<int, int>> seg;  // (start, count) in decimated indices
        int n = int(rt.x.size()), d = std::max(1, rt.decimation);
        std::vector<int> starts;
        for (int s : signals_.steps) starts.push_back((s + d - 1) / d);
        if (starts.empty() || starts[0] != 0) starts.insert(starts.begin(), 0);
        for (size_t i = 0; i < starts.size(); ++i) {
            int a = std::min(starts[i], n), b = i + 1 < starts.size() ? std::min(starts[i + 1], n) : n;
            if (b > a) seg.push_back({a, b - a});
        }
        return seg;
    };

    // re-fit the axes whenever the set of plotted lines changes; the user can zoom freely otherwise
    std::string sig = selJob_;
    for (const auto& l : lines) sig += "|" + l.label + ":" + std::to_string(l.td->re.size());
    if (sig != lastPlotSig_) {
        ImPlot::SetNextAxesToFit();
        lastPlotSig_ = sig;
    }

    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!cplx) {
        if (ImPlot::BeginPlot("##wave", avail)) {
            ImPlot::SetupAxis(ImAxis_X1, signals_.axis.c_str());
            ImPlot::SetupAxisFormat(ImAxis_X1, engFormatter, xUnit);
            ImPlot::SetupAxis(ImAxis_Y1, nullptr);
            ImPlot::SetupAxisFormat(ImAxis_Y1, engFormatter, const_cast<char*>(anyV || !anyI ? unitV : unitA));
            if (split) {
                ImPlot::SetupAxis(ImAxis_Y2, nullptr, ImPlotAxisFlags_AuxDefault);
                ImPlot::SetupAxisFormat(ImAxis_Y2, engFormatter, const_cast<char*>(unitA));
            }
            ImPlot::SetupLegend(ImPlotLocation_NorthEast);
            for (const auto& l : lines) {
                ImPlot::SetAxes(ImAxis_X1, split && l.current ? ImAxis_Y2 : ImAxis_Y1);
                auto seg = segments(*l.rt);
                for (size_t k = 0; k < seg.size(); ++k) {
                    // same label for every step keeps one legend entry and one colour per line
                    ImPlot::PlotLine(l.label.c_str(), l.rt->x.data() + seg[k].first, l.td->re.data() + seg[k].first,
                                     seg[k].second, ImPlotSpec(ImPlotProp_Flags, ImPlotLineFlags_SkipNaN));
                }
            }
            ImPlot::EndPlot();
        }
    } else {
        int rows = bodePhase_ ? 2 : 1;
        bool fitBode = false;  // subplots: SetNextAxesToFit applies to the next plot only
        if (lastBodeSig_ != lastPlotSig_) { fitBode = true; lastBodeSig_ = lastPlotSig_; }
        static float ratios[] = {0.62f, 0.38f};
        if (ImPlot::BeginSubplots("##bode", rows, 1, avail, ImPlotSubplotFlags_LinkAllX, rows == 2 ? ratios : nullptr)) {
            for (int part = 0; part < rows; ++part) {
                if (fitBode) ImPlot::SetNextAxesToFit();  // must precede BeginPlot
                if (!ImPlot::BeginPlot(part == 0 ? "##mag" : "##phase")) continue;
                ImPlot::SetupAxis(ImAxis_X1, part == rows - 1 ? signals_.axis.c_str() : nullptr);
                if (isFreq) ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
                ImPlot::SetupAxisFormat(ImAxis_X1, engFormatter, xUnit);
                ImPlot::SetupAxis(ImAxis_Y1, part == 0 ? "dB" : "deg");
                if (part == 0) ImPlot::SetupLegend(ImPlotLocation_NorthEast);
                for (const auto& l : lines) {
                    const auto& re = l.td->re;
                    const auto& im = l.td->im;
                    std::vector<double> y(re.size());
                    for (size_t i = 0; i < re.size(); ++i) {
                        double imv = i < im.size() ? im[i] : 0;
                        y[i] = part == 0 ? 20.0 * std::log10(std::hypot(re[i], imv) + 1e-300)
                                         : std::atan2(imv, re[i]) * 180.0 / 3.14159265358979323846;
                    }
                    for (const auto& sg : segments(*l.rt))
                        ImPlot::PlotLine(l.label.c_str(), l.rt->x.data() + sg.first, y.data() + sg.first, sg.second,
                                         ImPlotSpec(ImPlotProp_Flags, ImPlotLineFlags_SkipNaN));
                }
                ImPlot::EndPlot();
            }
            ImPlot::EndSubplots();
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void App::drawSweepPlot() {
    if (!ImGui::Begin("Sweep Plot")) { ImGui::End(); return; }
    if (!haveDetail_) {
        ImGui::TextDisabled("Select a job in the Queue.");
        ImGui::End();
        return;
    }
    auto params = detail_.paramNames();
    const auto& meas = detail_.measNames;
    if (params.empty() || meas.empty()) {
        ImGui::TextDisabled("Needs a swept job with at least one .meas.");
        ImGui::End();
        return;
    }
    sweepX_ = std::min(sweepX_, int(params.size()) - 1);
    sweepY_ = std::min(sweepY_, int(meas.size()) - 1);
    auto getter = [](void* data, int idx) -> const char* {
        return (*static_cast<const std::vector<std::string>*>(data))[size_t(idx)].c_str();
    };
    float w = ImGui::GetFontSize() * 9;
    ImGui::SetNextItemWidth(w);
    ImGui::Combo("X", &sweepX_, getter, &params, int(params.size()));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w);
    ImGui::Combo("Y", &sweepY_, getter, const_cast<std::vector<std::string>*>(&meas), int(meas.size()));
    ImGui::SameLine();
    ImGui::Checkbox("log X", &sweepLogX_);
    ImGui::SameLine();
    ImGui::Checkbox("log Y", &sweepLogY_);

    const std::string& px = params[size_t(sweepX_)];
    const std::string& my = meas[size_t(sweepY_)];
    // one line per combination of the other parameters
    std::map<std::string, std::vector<std::pair<double, double>>> groups;
    int skipped = 0;
    for (const auto& r : detail_.runs) {
        auto it = r.meas.find(my);
        auto xv = util::parseSpiceNumber(r.param(px));
        if (r.status != "done" || it == r.meas.end() || !it->second.hasValue || !xv) { ++skipped; continue; }
        std::string g;
        for (const auto& [k, v] : r.params)
            if (k != px) g += (g.empty() ? "" : ", ") + k + "=" + v;
        groups[g.empty() ? my : g].push_back({*xv, it->second.value});
    }
    if (skipped) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%d runs without a value)", skipped);
    }
    if (ImPlot::BeginPlot("##sweep", ImGui::GetContentRegionAvail())) {
        ImPlot::SetupAxes(px.c_str(), my.c_str(), ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        if (sweepLogX_) ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
        if (sweepLogY_) ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        ImPlot::SetupAxisFormat(ImAxis_X1, engFormatter, nullptr);
        ImPlot::SetupAxisFormat(ImAxis_Y1, engFormatter, nullptr);
        for (auto& [label, pts] : groups) {
            std::sort(pts.begin(), pts.end());
            std::vector<double> xs, ys;
            for (auto& p : pts) { xs.push_back(p.first); ys.push_back(p.second); }
            ImPlot::PlotLine(label.c_str(), xs.data(), ys.data(), int(xs.size()),
                             ImPlotSpec(ImPlotProp_Marker, ImPlotMarker_Circle, ImPlotProp_MarkerSize, 4.0f));
        }
        ImPlot::EndPlot();
    }
    ImGui::End();
}
