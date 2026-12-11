// "New Job" window: schematic, analysis, solver options, signals, .meas, params, sweep.
#include <algorithm>
#include <cstdlib>
#include <cfloat>
#include <cstdio>

#include "app.h"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "platform.h"
#include "../core/util.h"

static void helpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
}

static std::string humanBytes(size_t n) {
    char b[32];
    if (n < 1024) std::snprintf(b, sizeof b, "%zu B", n);
    else if (n < (1u << 20)) std::snprintf(b, sizeof b, "%.1f kB", double(n) / 1024);
    else std::snprintf(b, sizeof b, "%.1f MB", double(n) / (1 << 20));
    return b;
}

// Editable list of strings with a delete button per row. Returns index to delete or -1 handled inside.
static void stringList(const char* id, std::vector<std::string>& v, float width = -FLT_MIN) {
    ImGui::PushID(id);
    for (size_t i = 0; i < v.size(); ++i) {
        ImGui::PushID(int(i));
        ImGui::SetNextItemWidth(width < 0 ? ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() * 1.5f : width);
        ImGui::InputText("##s", &v[i]);
        ImGui::SameLine();
        if (ImGui::Button("x")) {
            v.erase(v.begin() + long(i));
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

static void keyValueTable(const char* id, std::vector<KeyValue>& v, const char* keyHdr, const char* valHdr) {
    if (ImGui::BeginTable(id, 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("on", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(keyHdr, ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(valHdr, ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < v.size(); ++i) {
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Checkbox("##on", &v[i].enabled);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##k", &v[i].key);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##v", &v[i].value);
            ImGui::TableNextColumn();
            bool del = ImGui::Button("x");
            ImGui::PopID();
            if (del) { v.erase(v.begin() + long(i)); break; }
        }
        ImGui::EndTable();
    }
    ImGui::PushID(id);
    if (ImGui::Button("+ Add")) v.push_back({"", "", true});
    ImGui::PopID();
}

void App::drawNewJob() {
    if (!ImGui::Begin("New Job")) { ImGui::End(); return; }

    // ---- schematic
    ImGui::SeparatorText("Schematic");
    float browseW = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - ImGui::GetStyle().ItemSpacing.x);
    std::string shown = schematicPath_.empty() ? std::string("(drop an .asc here or browse)") : schematicPath_;
    ImGui::InputText("##path", &shown, ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        if (auto p = platform::openFileDialog("Open schematic", {{"LTspice", "*.asc;*.net;*.cir"}}, lastDir_))
            openSchematic(*p);
    }
    if (!schematicPath_.empty()) {
        std::string hdr = "Files to upload: " + std::to_string(project_.files.size()) + " (" +
                          humanBytes(project_.totalBytes()) + ")###files";
        if (ImGui::CollapsingHeader(hdr.c_str())) {
            ImGui::Indent();
            for (const auto& f : project_.files) {
                ImGui::TextUnformatted(f.rel.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s%s", humanBytes(f.data.size()).c_str(), f.bundled ? "  (from elsewhere)" : "");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.localPath.c_str());
            }
            for (const auto& n : project_.notes) ImGui::TextDisabled("%s", n.c_str());
            if (ImGui::SmallButton("Add files...")) {
                if (auto ps = platform::openFilesDialog("Extra files to upload", {}, lastDir_)) {
                    for (auto& p : *ps) extraFiles_.push_back(p);
                    reloadProject();
                }
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Rescan")) reloadProject();
            ImGui::Unindent();
        }
        float lw = ImGui::CalcTextSize("Job name").x + ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - lw);
        ImGui::InputText("Job name", &jobName_);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
        ImGui::InputInt("Priority", &priority_);
        helpMarker("Higher priority jobs' runs start first.");
    }

    // ---- spec tabs
    ImGui::Spacing();
    float footer = ImGui::GetFrameHeightWithSpacing() * 2.2f;
    if (ImGui::BeginChild("##spec", ImVec2(0, -footer))) {
        if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
            auto tab = [&](const char* name, void (App::*draw)()) {
                ImGuiTabItemFlags f = wantTab_ == name ? ImGuiTabItemFlags_SetSelected : 0;
                if (ImGui::BeginTabItem(name, nullptr, f)) {
                    (this->*draw)();
                    ImGui::EndTabItem();
                }
            };
            tab("Analysis", &App::drawNewJobAnalysis);
            tab("Solver", &App::drawNewJobSolver);
            tab("Signals", &App::drawNewJobSignals);
            tab("Measure", &App::drawNewJobMeasure);
            tab("Params", &App::drawNewJobParams);
            tab("Sweep", &App::drawNewJobSweep);
            tab("Advanced", &App::drawNewJobAdvanced);
            wantTab_.clear();
            ImGui::EndTabBar();
        }
    }
    ImGui::EndChild();

    // ---- footer
    ImGui::Separator();
    std::string err;
    int runs = spec_.runCount(&err);
    bool canSubmit = !schematicPath_.empty() && project_.error.empty() && runs > 0 && !submitting_ && connected_;
    ImGui::BeginDisabled(!canSubmit);
    std::string label = runs > 1 ? "Submit " + std::to_string(runs) + " runs" : std::string("Submit");
    if (ImGui::Button(label.c_str(), ImVec2(ImGui::GetFontSize() * 10, 0))) submit();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!err.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", err.c_str());
    else if (schematicPath_.empty()) ImGui::TextDisabled("open a schematic first");
    else if (!connected_) ImGui::TextDisabled("server offline");
    else ImGui::TextDisabled("%s", submitMsg_.c_str());
    ImGui::End();
}

void App::drawNewJobAnalysis() {
    ImGui::Checkbox("Override the schematic's analysis command", &spec_.overrideAnalysis);
    if (!spec_.overrideAnalysis) {
        ImGui::TextDisabled("The .tran/.ac/... line in the schematic is used as is.");
        return;
    }
    AnalysisForm& a = spec_.analysis;
    static const char* types[] = {"Transient (.tran)", "AC (.ac)", "DC sweep (.dc)", "Operating point (.op)",
                                  "Noise (.noise)", "Transfer function (.tf)", "Custom"};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::Combo("Type", &a.type, types, IM_ARRAYSIZE(types));
    float w = ImGui::GetFontSize() * 8;
    auto field = [&](const char* label, std::string* s, const char* help = nullptr) {
        ImGui::SetNextItemWidth(w);
        ImGui::InputText(label, s);
        if (help) helpMarker(help);
    };
    static const char* acKinds[] = {"decade", "octave", "linear"};
    switch (a.type) {
        case AnalysisForm::Tran:
            field("Stop time", &a.tranStop);
            field("Start saving at", &a.tranStart, "Data before this time is not saved.");
            field("Max timestep", &a.tranMaxStep, "Leave empty for automatic.");
            ImGui::Checkbox("Start external sources at 0 (startup)", &a.tranStartup);
            ImGui::Checkbox("Skip initial op point (uic)", &a.tranUic);
            ImGui::Checkbox("Stop at steady state (steady)", &a.tranSteady);
            break;
        case AnalysisForm::Noise:
            field("Output", &a.noiseOut);
            field("Input source", &a.noiseSrc);
            [[fallthrough]];
        case AnalysisForm::Ac:
            ImGui::SetNextItemWidth(w);
            ImGui::Combo("Sweep", &a.acSweep, acKinds, 3);
            field(a.acSweep == 2 ? "Points total" : "Points per interval", &a.acPoints);
            field("Start freq", &a.acStart);
            field("Stop freq", &a.acStop);
            break;
        case AnalysisForm::Dc:
            field("Source", &a.dcSource);
            field("Start", &a.dcStart);
            field("Stop", &a.dcStop);
            field("Increment", &a.dcStep);
            break;
        case AnalysisForm::Tf:
            field("Output", &a.tfOut);
            field("Source", &a.tfSrc);
            break;
        case AnalysisForm::Custom:
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##custom", &a.custom);
            break;
        default: break;
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Result:");
    ImGui::SameLine();
    ImGui::TextUnformatted(a.line().c_str());
}

void App::drawNewJobSolver() {
    ImGui::TextDisabled("Ticked options are written as one .options line.");
    if (ImGui::BeginTable("##opts", 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("on", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        const auto& known = standardOptions();
        for (size_t i = 0; i < spec_.options.size(); ++i) {
            KeyValue& o = spec_.options[i];
            const OptionInfo* info = nullptr;
            for (const auto& s : known)
                if (o.key == s.key) info = &s;
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Checkbox("##on", &o.enabled);
            ImGui::TableNextColumn();
            if (info) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(o.key.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nLTspice default: %s", info->help, *info->deflt ? info->deflt : "-");
            } else {
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputText("##k", &o.key);
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!o.enabled);
            if (info && info->isFlag) {
                ImGui::TextDisabled("(flag)");
            } else if (o.key == "method") {
                static const char* m[] = {"trap", "modtrap", "gear"};
                int cur = o.value == "trap" ? 0 : o.value == "gear" ? 2 : 1;
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::Combo("##v", &cur, m, 3)) o.value = m[cur];
            } else {
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputText("##v", &o.value);
            }
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            bool del = !info && ImGui::Button("x");
            ImGui::PopID();
            if (del) { spec_.options.erase(spec_.options.begin() + long(i)); break; }
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("+ Custom option")) spec_.options.push_back({"", "", true});
    ImGui::SameLine();
    if (ImGui::Button("Untick all"))
        for (auto& o : spec_.options) o.enabled = false;
}

void App::drawNewJobSignals() {
    ImGui::TextWrapped("Signals to save in the .raw file. Leave empty to save everything. "
                       "Signals used in .meas lines are added automatically.");
    ImGui::TextDisabled("Tip: click wires and parts in the Schematic window (mode: New job).");
    stringList("save", spec_.save);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
    bool add = ImGui::InputTextWithHint("##new", "V(out) or I(R1)", &newSave_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    add |= ImGui::Button("Add");
    if (add) {
        for (auto& s : util::split(newSave_, ' ')) spec_.save.push_back(s);
        newSave_.clear();
        ImGui::SetKeyboardFocusHere(-1);
    }
    if (!spec_.save.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Clear")) spec_.save.clear();
    }
    // offer signals from the selected finished job as quick picks
    if (!signals_.signals.empty()) {
        ImGui::SeparatorText("From the selected run");
        float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (const auto& s : signals_.signals) {
            bool has = std::find(spec_.save.begin(), spec_.save.end(), s.name) != spec_.save.end();
            if (has) continue;
            if (ImGui::SmallButton(s.name.c_str())) spec_.save.push_back(s.name);
            float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(s.name.c_str()).x;
            if (next < right) ImGui::SameLine();
        }
        ImGui::NewLine();
    }
}

void App::drawNewJobMeasure() {
    MeasForm& m = measForm_;
    ImGui::SeparatorText("Builder");
    float w = ImGui::GetFontSize() * 9;
    static const char* an[] = {"tran", "ac", "dc"};
    static const char* edges[] = {"RISE", "FALL", "CROSS"};
    ImGui::SetNextItemWidth(w);
    ImGui::InputText("Name", &m.name);
    ImGui::SetNextItemWidth(w);
    ImGui::Combo("Analysis", &m.analysis, an, 3);
    ImGui::SetNextItemWidth(w);
    ImGui::Combo("Function", &m.func, MeasForm::kFuncNames, 9);
    if (m.func != MeasForm::TrigTarg) {
        ImGui::SetNextItemWidth(w * 1.5f);
        ImGui::InputText("Expression", &m.expr);
    }
    if (m.func <= MeasForm::Integ) {
        ImGui::SetNextItemWidth(w);
        ImGui::InputText("From", &m.from);
        ImGui::SetNextItemWidth(w);
        ImGui::InputText("To", &m.to);
    } else if (m.func == MeasForm::FindAt) {
        ImGui::SetNextItemWidth(w);
        ImGui::InputText("At", &m.at);
    } else {
        const char* trigLbl = m.func == MeasForm::When ? "When" : "Trig";
        ImGui::PushID("trig");
        ImGui::SetNextItemWidth(w * 1.2f);
        ImGui::InputText(trigLbl, &m.trigExpr);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w * 0.6f);
        ImGui::InputText("=", &m.trigVal);
        ImGui::SetNextItemWidth(w * 0.8f);
        ImGui::Combo("Edge", &m.trigEdge, edges, 3);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w * 0.5f);
        ImGui::InputText("#", &m.trigNum);
        ImGui::PopID();
        if (m.func == MeasForm::TrigTarg) {
            ImGui::PushID("targ");
            ImGui::SetNextItemWidth(w * 1.2f);
            ImGui::InputText("Targ", &m.targExpr);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(w * 0.6f);
            ImGui::InputText("=", &m.targVal);
            ImGui::SetNextItemWidth(w * 0.8f);
            ImGui::Combo("Edge", &m.targEdge, edges, 3);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(w * 0.5f);
            ImGui::InputText("#", &m.targNum);
            ImGui::PopID();
        }
    }
    std::string line = m.line();
    ImGui::TextDisabled("%s", line.c_str());
    if (ImGui::Button("Add measurement")) {
        spec_.meas.push_back(line);
        // bump a trailing number in the name: m1 -> m2
        size_t k = m.name.find_last_not_of("0123456789");
        if (k != std::string::npos && k + 1 < m.name.size())
            m.name = m.name.substr(0, k + 1) + std::to_string(std::atoi(m.name.c_str() + k + 1) + 1);
        else
            m.name += "2";
    }

    ImGui::SeparatorText(".meas lines");
    stringList("meas", spec_.meas);
    if (ImGui::Button("+ Blank line")) spec_.meas.push_back(".meas tran ");
    ImGui::SameLine();
    if (ImGui::Button("Paste lines")) {
        if (const char* clip = ImGui::GetClipboardText())
            for (auto& l : util::split(clip, '\n'))
                if (util::lower(l).rfind(".meas", 0) == 0) spec_.meas.push_back(l);
    }
    helpMarker("Adds every line starting with .meas from the clipboard.");
}

void App::drawNewJobParams() {
    ImGui::SeparatorText(".param overrides");
    ImGui::TextDisabled("Replace values of .param lines in the schematic, or add new ones.");
    keyValueTable("##params", spec_.params, "Name", "Value");
    ImGui::SeparatorText("Component values");
    ImGui::TextDisabled("R, C, L, V, I only: everything after the two nodes is replaced.");
    keyValueTable("##values", spec_.values, "Ref (R1)", "Value (10k, PULSE(...))");
}

void App::drawNewJobSweep() {
    ImGui::TextWrapped("Each combination becomes a separate run executed in parallel on the server. "
                       "Swept names must be used as {Name} in the schematic.");
    int mode = spec_.sweepZip ? 1 : 0;
    ImGui::RadioButton("Grid (every combination)", &mode, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Zip (pair values up)", &mode, 1);
    spec_.sweepZip = mode == 1;

    static const char* kinds[] = {"List", "Linear", "Log (per decade)", "Count (linspace)"};
    static const char* thirdLbl[] = {"", "Step", "Per decade", "Count"};
    if (ImGui::BeginTable("##sweep", 6, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("Values", ImGuiTableColumnFlags_WidthStretch, 2.4f);
        ImGui::TableSetupColumn("n", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < spec_.sweep.size(); ++i) {
            SweepVar& v = spec_.sweep[i];
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##n", &v.name);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::Combo("##k", &v.kind, kinds, 4);
            ImGui::TableNextColumn();
            if (v.kind == SweepVar::List) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##l", "1k, 10k, 100k", &v.list);
            } else {
                float third = (ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
                ImGui::SetNextItemWidth(third);
                ImGui::InputTextWithHint("##a", "start", &v.start);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(third);
                ImGui::InputTextWithHint("##b", "stop", &v.stop);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(third);
                ImGui::InputTextWithHint("##c", thirdLbl[v.kind], &v.step);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", thirdLbl[v.kind]);
            }
            ImGui::TableNextColumn();
            std::string e;
            int n = v.count(&e);
            if (n < 0) {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "!");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", e.c_str());
            } else {
                ImGui::Text("%d", n);
            }
            ImGui::TableNextColumn();
            bool up = i > 0 && ImGui::ArrowButton("##up", ImGuiDir_Up);
            ImGui::TableNextColumn();
            bool del = ImGui::Button("x");
            ImGui::PopID();
            if (up) { std::swap(spec_.sweep[i], spec_.sweep[i - 1]); break; }
            if (del) { spec_.sweep.erase(spec_.sweep.begin() + long(i)); break; }
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("+ Sweep variable")) {
        SweepVar v;
        v.name = spec_.sweep.empty() ? "Rload" : "p" + std::to_string(spec_.sweep.size() + 1);
        spec_.sweep.push_back(v);
    }
    std::string err;
    int runs = spec_.runCount(&err);
    ImGui::SameLine();
    if (runs < 0) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", err.c_str());
    else ImGui::Text("%d run%s", runs, runs == 1 ? "" : "s");
}

void App::drawNewJobAdvanced() {
    static const char* strip[] = {"Auto (remove when sweeping)", "Always remove", "Keep"};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::Combo("Schematic's .step lines", &spec_.stripStep, strip, 3);
    helpMarker("Keeping .step runs those steps serially inside each run; the waveform view shows each step.");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
    ImGui::InputDouble("Run timeout (s)", &spec_.timeoutSec, 0, 0, "%.0f");
    helpMarker("0 = server default (1 h). A run taking longer is killed and marked failed.");

    ImGui::SeparatorText("Extra SPICE lines");
    stringList("dirs", spec_.directives);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    bool add = ImGui::InputTextWithHint("##nd", ".ic V(out)=0", &newDirective_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("Add##dir") || add) && !util::trim(newDirective_).empty()) {
        spec_.directives.push_back(newDirective_);
        newDirective_.clear();
    }

    ImGui::SeparatorText("Spec JSON");
    std::string js = spec_.toJson().dump();
    ImGui::TextWrapped("%s", js.c_str());
    if (ImGui::SmallButton("Copy JSON")) ImGui::SetClipboardText(js.c_str());
    helpMarker("Same format as `ltsim_cli.py submit --spec`.");
    if (ImGui::SmallButton("Reset all settings")) ImGui::OpenPopup("reset?");
    if (ImGui::BeginPopup("reset?")) {
        ImGui::TextUnformatted("Clear every setting in this job editor?");
        if (ImGui::Button("Reset")) { spec_ = Spec(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
