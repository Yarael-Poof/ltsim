// "Schematic" window: draws the server-parsed schematic, pan/zoom, hover highlight,
// click a wire for V(net) or a part for its current.
#include <algorithm>
#include <cfloat>
#include <cmath>

#include "app.h"
#include "imgui.h"
#include "../core/util.h"

namespace {

const ImU32 kBg = IM_COL32(22, 24, 28, 255);
const ImU32 kWire = IM_COL32(90, 160, 235, 255);
const ImU32 kSym = IM_COL32(215, 215, 210, 255);
const ImU32 kSymMissing = IM_COL32(230, 90, 80, 255);
const ImU32 kHover = IM_COL32(255, 220, 60, 255);
const ImU32 kProbed = IM_COL32(255, 140, 40, 255);
const ImU32 kDirective = IM_COL32(230, 180, 90, 255);
const ImU32 kComment = IM_COL32(120, 150, 190, 255);
const ImU32 kText = IM_COL32(190, 190, 185, 255);
const ImU32 kFlag = IM_COL32(150, 210, 150, 255);

struct Xf {
    ImVec2 p0, size;
    double cx, cy, scale;
    ImVec2 operator()(double x, double y) const {
        return ImVec2(p0.x + size.x * 0.5f + float((x - cx) * scale), p0.y + size.y * 0.5f + float((y - cy) * scale));
    }
    double wx(float sx) const { return cx + (sx - p0.x - size.x * 0.5) / scale; }
    double wy(float sy) const { return cy + (sy - p0.y - size.y * 0.5) / scale; }
};

void drawText(ImDrawList* dl, const Xf& xf, int x, int y, int size, TextAlign al, const std::string& text, ImU32 col) {
    if (text.empty()) return;
    float px = float(14.0 * xf.scale * std::max(1, size) / 2.0);
    if (px < 5.0f) return;  // unreadable: skip
    ImFont* font = ImGui::GetFont();
    ImVec2 sz = font->CalcTextSizeA(px, FLT_MAX, 0.0f, text.c_str());
    ImVec2 p = xf(x, y);
    switch (al) {
        case TextAlign::Left: p.y -= sz.y * 0.5f; break;
        case TextAlign::Right: p.x -= sz.x; p.y -= sz.y * 0.5f; break;
        case TextAlign::Top: p.x -= sz.x * 0.5f; break;
        case TextAlign::Bottom: p.x -= sz.x * 0.5f; p.y -= sz.y; break;
        case TextAlign::Center: p.x -= sz.x * 0.5f; p.y -= sz.y * 0.5f; break;
    }
    dl->AddText(font, px, p, col, text.c_str());
}

void ellipse(ImDrawList* dl, const Xf& xf, const std::array<int, 4>& b, ImU32 col, float th) {
    double cx = (b[0] + b[2]) * 0.5, cy = (b[1] + b[3]) * 0.5, rx = (b[2] - b[0]) * 0.5, ry = (b[3] - b[1]) * 0.5;
    ImVec2 pts[48];
    for (int i = 0; i < 48; ++i) {
        double t = 2.0 * 3.14159265358979 * i / 48;
        pts[i] = xf(cx + rx * std::cos(t), cy + ry * std::sin(t));
    }
    dl->AddPolyline(pts, 48, col, ImDrawFlags_Closed, th);
}

}  // namespace

void App::drawSchematic() {
    if (!ImGui::Begin("Schematic")) { ImGui::End(); return; }

    ImGui::RadioButton("New job", &schMode_, 0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Probes are added to the New Job's .save list");
    ImGui::SameLine();
    ImGui::RadioButton("Selected job", &schMode_, 1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Probes are plotted in Waveforms");
    ImGui::SameLine();
    bool fit = ImGui::Button("Fit");
    ImGui::SameLine();

    SchState& st = schMode_ == 0 ? schNew_ : schJob_;
    // wait until the server has netlisted the job, or the net names would be missing
    if (schMode_ == 1 && !selJob_.empty() && st.key != selJob_ && !st.loading && haveDetail_ && detail_.id == selJob_ &&
        detail_.state != "preparing")
        requestSchematicJob();

    const char* empty = nullptr;
    if (schMode_ == 0 && schematicPath_.empty()) empty = "Open a schematic (File > Open, or drop an .asc on the window).";
    else if (schMode_ == 1 && selJob_.empty()) empty = "Select a job in the Queue.";
    if (empty) {
        ImGui::NewLine();
        ImGui::TextDisabled("%s", empty);
        ImGui::End();
        return;
    }
    if (st.loading) ImGui::TextDisabled("netlisting...");
    else if (!st.error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "%s", st.error.c_str());
    else if (!st.sch.warnings.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1), "%zu warning%s", st.sch.warnings.size(),
                           st.sch.warnings.size() == 1 ? "" : "s");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", util::join(st.sch.warnings, "\n").c_str());
    } else {
        ImGui::TextDisabled("click a wire: V(net)   click a part: I(part)   wheel: zoom   right-drag: pan");
    }
    if (!st.have) { ImGui::End(); return; }
    const Schematic& sch = st.sch;
    SchView& v = st.view;

    // ---- canvas + input
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.x = std::max(size.x, 50.0f);
    size.y = std::max(size.y, 50.0f);
    ImGui::InvisibleButton("##canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();

    if (fit || v.fitPending || (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
        double w = std::max(1, sch.bbox[2] - sch.bbox[0]) + 64.0, h = std::max(1, sch.bbox[3] - sch.bbox[1]) + 64.0;
        v.scale = std::min(size.x / w, size.y / h);
        v.cx = (sch.bbox[0] + sch.bbox[2]) * 0.5;
        v.cy = (sch.bbox[1] + sch.bbox[3]) * 0.5;
        v.fitPending = false;
    }
    Xf xf{p0, size, v.cx, v.cy, v.scale};
    if (hovered && io.MouseWheel != 0) {
        double mx = xf.wx(io.MousePos.x), my = xf.wy(io.MousePos.y);
        v.scale = std::clamp(v.scale * std::pow(1.2, io.MouseWheel), 0.05, 40.0);
        v.cx = mx - (io.MousePos.x - p0.x - size.x * 0.5) / v.scale;
        v.cy = my - (io.MousePos.y - p0.y - size.y * 0.5) / v.scale;
    }
    if (ImGui::IsItemActive() &&
        (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) {
        v.cx -= io.MouseDelta.x / v.scale;
        v.cy -= io.MouseDelta.y / v.scale;
    }
    xf = Xf{p0, size, v.cx, v.cy, v.scale};

    Probe hp;
    double tol = 7.0 / v.scale;  // 7 px pick radius
    if (schForceHover_) hp = hitTest(sch, schHoverX_, schHoverY_, tol);
    else if (hovered) hp = hitTest(sch, xf.wx(io.MousePos.x), xf.wy(io.MousePos.y), tol);
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !hp.signal.empty()) toggleProbe(hp.signal);

    // ---- draw
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p1(p0.x + size.x, p0.y + size.y);
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, kBg);
    float th = float(std::clamp(v.scale * 1.2, 1.0, 3.0));

    auto netColor = [&](int net, ImU32 base) -> ImU32 {
        if (hp.kind == Probe::Net && net == hp.net) return kHover;
        if (net >= 0 && net < int(sch.nets.size()) && isProbed(sch.nets[size_t(net)].signal)) return kProbed;
        return base;
    };
    for (const auto& w : sch.wires) {
        ImU32 c = netColor(w.net, kWire);
        dl->AddLine(xf(w.x1, w.y1), xf(w.x2, w.y2), c, c == kWire ? th : th + 1.5f);
    }
    for (const auto& j : sch.junctions) {
        ImU32 c = kWire;
        for (const auto& w : sch.wires)  // colour the dot like its net
            if ((w.x1 == j[0] && w.y1 == j[1]) || (w.x2 == j[0] && w.y2 == j[1])) { c = netColor(w.net, kWire); break; }
        dl->AddCircleFilled(xf(j[0], j[1]), std::max(2.5f, float(4.0 * v.scale)), c);
    }

    for (size_t i = 0; i < sch.symbols.size(); ++i) {
        const SchSymbol& s = sch.symbols[i];
        ImU32 c = s.missing ? kSymMissing : kSym;
        bool hov = hp.kind == Probe::Current && hp.symbol == int(i);
        if (hov) c = kHover;
        else if (!s.current.empty() && isProbed(s.current)) c = kProbed;
        for (const auto& l : s.lines) dl->AddLine(xf(l[0], l[1]), xf(l[2], l[3]), c, th);
        for (const auto& r : s.rects) dl->AddRect(xf(r[0], r[1]), xf(r[2], r[3]), c, 0.0f, 0, th);
        for (const auto& e : s.circles) ellipse(dl, xf, e, c, th);
        for (const auto& a : s.arcs) {
            auto pts = arcPoints(a, 24);
            std::vector<ImVec2> sp;
            for (const auto& p : pts) sp.push_back(xf(p[0], p[1]));
            dl->AddPolyline(sp.data(), int(sp.size()), c, 0, th);
        }
        if (s.missing) {
            dl->AddRect(xf(s.bbox[0] - 8, s.bbox[1] - 8), xf(s.bbox[2] + 8, s.bbox[3] + 8), c, 0.0f, 0, th);
            drawText(dl, xf, (s.bbox[0] + s.bbox[2]) / 2, (s.bbox[1] + s.bbox[3]) / 2, 2, TextAlign::Center,
                     "? " + s.symbol, c);
        }
        for (const auto& t : s.texts) drawText(dl, xf, t.x, t.y, t.size, t.align, t.text, hov ? kHover : kText);
        for (size_t k = 0; k < s.pins.size(); ++k) {
            const SchPin& p = s.pins[k];
            bool pinHov = hp.symbol == int(i) && (hov || (hp.kind == Probe::Net && hp.net == p.net));
            if (!pinHov && !s.missing) continue;
            ImVec2 q = xf(p.x, p.y);
            float r = std::max(2.0f, float(3.0 * v.scale));
            dl->AddRect(ImVec2(q.x - r, q.y - r), ImVec2(q.x + r, q.y + r), hov && int(k) == hp.pin ? kProbed : kHover);
        }
    }

    for (const auto& f : sch.flags) {
        ImU32 c = netColor(f.net, f.ground ? kSym : kFlag);
        if (f.ground) {  // LTspice ground: a downward triangle under the point
            dl->AddLine(xf(f.x - 16, f.y), xf(f.x + 16, f.y), c, th);
            dl->AddLine(xf(f.x - 16, f.y), xf(f.x, f.y + 16), c, th);
            dl->AddLine(xf(f.x + 16, f.y), xf(f.x, f.y + 16), c, th);
        } else {
            ImVec2 q = xf(f.x, f.y);
            float r = std::max(2.0f, float(2.5 * v.scale));
            dl->AddRectFilled(ImVec2(q.x - r, q.y - r), ImVec2(q.x + r, q.y + r), c);
            drawText(dl, xf, f.x, f.y - 6, 2, TextAlign::Bottom, f.name, c);
        }
    }
    for (const auto& t : sch.texts)
        drawText(dl, xf, t.x, t.y, t.size, t.align, t.text, t.directive ? kDirective : kComment);

    // probe legend in the corner
    if (hp.kind != Probe::None) {
        std::string lbl = hp.label + (hp.signal.empty() ? "" : isProbed(hp.signal) ? "   (click to remove)" : "   (click to add)");
        ImVec2 ts = ImGui::CalcTextSize(lbl.c_str());
        ImVec2 a(p0.x + 6, p1.y - ts.y - 10), b(a.x + ts.x + 12, p1.y - 4);
        dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 200), 4.0f);
        dl->AddText(ImVec2(a.x + 6, a.y + 3), hp.signal.empty() ? kText : kHover, lbl.c_str());
    }
    dl->PopClipRect();
    ImGui::End();
}
