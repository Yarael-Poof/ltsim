// "Queue" (all jobs) and "Results" (runs of the selected job) windows.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <ctime>

#include "app.h"
#include "imgui.h"
#include "../core/util.h"

static ImVec4 stateColor(const std::string& s) {
    if (s == "done") return ImVec4(0.45f, 0.85f, 0.45f, 1);
    if (s == "failed") return ImVec4(1.0f, 0.45f, 0.4f, 1);
    if (s == "partial") return ImVec4(1.0f, 0.75f, 0.3f, 1);
    if (s == "running") return ImVec4(0.45f, 0.7f, 1.0f, 1);
    if (s == "cancelled") return ImVec4(0.6f, 0.6f, 0.6f, 1);
    return ImVec4(0.8f, 0.8f, 0.8f, 1);  // queued / preparing
}

static std::string timeStr(double t) {
    if (t <= 0) return "";
    std::time_t tt = std::time_t(t);
    char b[32];
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    std::strftime(b, sizeof b, "%d %b %H:%M", &tmv);
    return b;
}

void App::drawQueue() {
    if (!ImGui::Begin("Queue")) { ImGui::End(); return; }
    if (jobs_.empty()) {
        ImGui::TextDisabled(connected_ ? "No jobs on the server yet." : "Not connected.");
        ImGui::End();
        return;
    }
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable |
                         ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##jobs", 6, tf)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("Progress", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Failed", ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn("Pri", ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableSetupColumn("Submitted", ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableHeadersRow();
        // newest first
        for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
            const JobSummary& j = *it;
            ImGui::PushID(j.id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool sel = j.id == selJob_;
            if (ImGui::Selectable(j.name.c_str(), sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
                selectJob(j.id);
            if (ImGui::IsItemHovered() && !j.error.empty()) ImGui::SetTooltip("%s", j.error.c_str());
            if (ImGui::BeginPopupContextItem("##ctx")) {
                selectJob(j.id);
                if (ImGui::MenuItem("Cancel", nullptr, false, j.active())) cancelJob(j.id, false);
                if (ImGui::MenuItem("Load its settings into New Job", nullptr, false, haveDetail_ && detail_.id == j.id))
                    loadSpecFromJob();
                if (ImGui::MenuItem("Show base netlist"))
                    showText("Netlist: " + j.name, [id = j.id](const Api& a) { return a.baseNetlist(id); });
                ImGui::Separator();
                if (ImGui::MenuItem("Delete from server")) cancelJob(j.id, true);
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(stateColor(j.state), "%s", j.state.c_str());
            ImGui::TableNextColumn();
            float frac = j.nRuns ? float(j.finishedRuns()) / float(j.nRuns) : 0.0f;
            std::string ov = std::to_string(j.finishedRuns()) + "/" + std::to_string(j.nRuns);
            if (j.count("running")) ov += "  (" + std::to_string(j.count("running")) + " running)";
            ImVec4 bar = j.count("failed") ? ImVec4(0.75f, 0.35f, 0.3f, 1) : j.state == "done" ? ImVec4(0.25f, 0.55f, 0.3f, 1)
                                                                                    : ImVec4(0.25f, 0.45f, 0.75f, 1);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, bar);
            ImGui::ProgressBar(frac, ImVec2(-FLT_MIN, 0), ov.c_str());
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            if (j.count("failed")) ImGui::TextColored(stateColor("failed"), "%d", j.count("failed"));
            ImGui::TableNextColumn();
            ImGui::Text("%d", j.priority);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(timeStr(j.created).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

// ------------------------------------------------------------------ results
namespace {
struct SortKey {
    int column;  // 0 run, 1 status, 2 time, 3.. params then meas
    bool asc;
};

double numericOr(const std::string& s, bool& ok) {
    auto v = util::parseSpiceNumber(s);
    ok = bool(v);
    return v.value_or(0);
}
}  // namespace

void App::drawResults() {
    std::string title = haveDetail_ ? "Results: " + detail_.name + "###Results" : std::string("Results###Results");
    if (!ImGui::Begin(title.c_str())) { ImGui::End(); return; }
    if (selJob_.empty()) {
        ImGui::TextDisabled("Select a job in the Queue.");
        ImGui::End();
        return;
    }
    if (!haveDetail_) {
        ImGui::TextDisabled("loading...");
        ImGui::End();
        return;
    }
    const JobDetail& d = detail_;
    auto params = d.paramNames();

    // toolbar
    if (ImGui::Button("Export CSV...")) exportCsv();
    ImGui::SameLine();
    if (ImGui::Button("Netlist")) showText("Netlist: " + d.name, [id = d.id](const Api& a) { return a.baseNetlist(id); });
    ImGui::SameLine();
    if (ImGui::Button("Reuse settings")) loadSpecFromJob();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy this job's spec into the New Job editor");
    if (d.active()) {
        ImGui::SameLine();
        if (ImGui::Button("Cancel job")) cancelJob(d.id, false);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%zu selected", selRuns_.size());
    if (!d.error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", d.error.c_str());

    int nCols = 3 + int(params.size()) + int(d.measNames.size());
    if (nCols > 60) nCols = 60;  // ImGui table column limit is large, but keep it sane
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable |
                         ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_Sortable |
                         ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Hideable;
    if (ImGui::BeginTable("##runs", nCols, tf)) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_DefaultSort);
        ImGui::TableSetupColumn("Status");
        ImGui::TableSetupColumn("Time");
        int c = 3;
        for (const auto& p : params)
            if (c++ < nCols) ImGui::TableSetupColumn(p.c_str());
        for (const auto& m : d.measNames)
            if (c++ < nCols) ImGui::TableSetupColumn(m.c_str());
        ImGui::TableHeadersRow();

        // sorting
        if (ImGuiTableSortSpecs* ss = ImGui::TableGetSortSpecs()) {
            if (ss->SpecsDirty || resortRows_ || rowOrder_.size() != d.runs.size()) {
                rowOrder_.resize(d.runs.size());
                for (size_t i = 0; i < rowOrder_.size(); ++i) rowOrder_[i] = int(i);
                if (ss->SpecsCount > 0) {
                    SortKey k{ss->Specs[0].ColumnIndex, ss->Specs[0].SortDirection == ImGuiSortDirection_Ascending};
                    auto key = [&](const RunInfo& r, bool& numeric) -> std::pair<double, std::string> {
                        numeric = true;
                        if (k.column == 0) return {double(r.index), ""};
                        if (k.column == 1) { numeric = false; return {0, r.status}; }
                        if (k.column == 2) return {r.duration(), ""};
                        int pi = k.column - 3;
                        if (pi < int(params.size())) {
                            std::string v = r.param(params[size_t(pi)]);
                            double x = numericOr(v, numeric);
                            return {x, v};
                        }
                        int mi = pi - int(params.size());
                        auto it = mi < int(d.measNames.size()) ? r.meas.find(d.measNames[size_t(mi)]) : r.meas.end();
                        if (it == r.meas.end() || !it->second.hasValue) return {-HUGE_VAL, ""};
                        return {it->second.value, ""};
                    };
                    std::stable_sort(rowOrder_.begin(), rowOrder_.end(), [&](int a, int b) {
                        bool na, nb;
                        auto ka = key(d.runs[size_t(a)], na), kb = key(d.runs[size_t(b)], nb);
                        bool less = (na && nb) ? ka.first < kb.first : ka.second < kb.second;
                        bool greater = (na && nb) ? kb.first < ka.first : kb.second < ka.second;
                        return k.asc ? less : greater;
                    });
                }
                ss->SpecsDirty = false;
                resortRows_ = false;
            }
        }

        bool ctrl = ImGui::GetIO().KeyCtrl, shift = ImGui::GetIO().KeyShift;
        ImGuiListClipper clip;
        clip.Begin(int(rowOrder_.size()));
        while (clip.Step()) {
            for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
                const RunInfo& r = d.runs[size_t(rowOrder_[size_t(row)])];
                ImGui::PushID(r.index);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                bool sel = selRuns_.count(r.index) > 0;
                char lbl[16];
                std::snprintf(lbl, sizeof lbl, "%d", r.index);
                if (ImGui::Selectable(lbl, sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                    if (shift && lastClickedRow_ >= 0) {
                        int a = std::min(lastClickedRow_, row), b = std::max(lastClickedRow_, row);
                        if (!ctrl) selRuns_.clear();
                        for (int k = a; k <= b; ++k) selRuns_.insert(d.runs[size_t(rowOrder_[size_t(k)])].index);
                    } else if (ctrl) {
                        if (sel) selRuns_.erase(r.index);
                        else selRuns_.insert(r.index);
                        lastClickedRow_ = row;
                    } else {
                        selRuns_ = {r.index};
                        lastClickedRow_ = row;
                    }
                }
                if (ImGui::BeginPopupContextItem("##rctx")) {
                    std::string tag = d.name + " #" + std::to_string(r.index);
                    if (ImGui::MenuItem("Show log"))
                        showText("Log: " + tag, [id = d.id, i = r.index](const Api& a) { return a.runText(id, i, "log"); });
                    if (ImGui::MenuItem("Show netlist"))
                        showText("Netlist: " + tag, [id = d.id, i = r.index](const Api& a) { return a.runText(id, i, "net"); });
                    if (ImGui::MenuItem("Save .raw as...", nullptr, false, r.hasRaw)) saveRaw(r.index);
                    ImGui::Separator();
                    if (ImGui::MenuItem("Select all finished")) {
                        selRuns_.clear();
                        for (const auto& x : d.runs)
                            if (x.hasRaw) selRuns_.insert(x.index);
                    }
                    ImGui::EndPopup();
                }
                ImGui::TableNextColumn();
                ImGui::TextColored(stateColor(r.status), "%s", r.status.c_str());
                if (ImGui::IsItemHovered() && (!r.message.empty() || !r.warnings.empty())) {
                    std::string tip = r.message;
                    for (const auto& w : r.warnings) tip += (tip.empty() ? "" : "\n") + w;
                    ImGui::SetTooltip("%s", tip.c_str());
                }
                ImGui::TableNextColumn();
                if (r.duration() > 0) ImGui::Text("%.1fs", r.duration());
                int col = 3;
                for (const auto& p : params) {
                    if (col++ >= nCols) break;
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(r.param(p).c_str());
                }
                for (const auto& m : d.measNames) {
                    if (col++ >= nCols) break;
                    ImGui::TableNextColumn();
                    auto it = r.meas.find(m);
                    if (it == r.meas.end()) continue;
                    const MeasResult& mr = it->second;
                    if (mr.failed) ImGui::TextColored(stateColor("failed"), "FAIL");
                    else if (mr.hasValue) ImGui::Text("%.6g", mr.value);
                    else ImGui::TextUnformatted(mr.text.c_str());
                    if (ImGui::IsItemHovered() && !mr.text.empty()) ImGui::SetTooltip("%s", mr.text.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
