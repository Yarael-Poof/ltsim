#include "schematic.h"

#include <algorithm>
#include <cmath>

static constexpr double kPi = 3.14159265358979323846;

static TextAlign alignOf(const std::string& a) {
    if (a == "Right") return TextAlign::Right;
    if (a == "Top") return TextAlign::Top;
    if (a == "Bottom") return TextAlign::Bottom;
    if (a == "Center") return TextAlign::Center;
    return TextAlign::Left;
}

template <size_t N>
static std::vector<std::array<int, N>> intRows(const json::Value& v) {
    std::vector<std::array<int, N>> out;
    for (const auto& row : v.items()) {
        std::array<int, N> a{};
        for (size_t i = 0; i < N; ++i) a[i] = int(row[i].asInt());
        out.push_back(a);
    }
    return out;
}

static SchText parseText(const json::Value& t) {
    SchText s;
    s.x = int(t["x"].asInt());
    s.y = int(t["y"].asInt());
    s.size = int(t["size"].asInt(2));
    s.align = alignOf(t["align"].str());
    s.text = t["text"].str();
    s.directive = t["directive"].asBool();
    return s;
}

Schematic parseSchematic(const json::Value& v) {
    Schematic s;
    for (int i = 0; i < 4; ++i) s.bbox[size_t(i)] = int(v["bbox"][size_t(i)].asInt());
    for (const auto& w : v["wires"].items()) {
        const auto& p = w["pts"];
        s.wires.push_back({int(p[0].asInt()), int(p[1].asInt()), int(p[2].asInt()), int(p[3].asInt()), int(w["net"].asInt(-1))});
    }
    for (const auto& n : v["nets"].items()) s.nets.push_back({n["name"].str(), n["signal"].str(), n["ground"].asBool()});
    for (const auto& f : v["flags"].items())
        s.flags.push_back({int(f["x"].asInt()), int(f["y"].asInt()), int(f["net"].asInt(-1)), f["name"].str(), f["ground"].asBool()});
    for (const auto& j : v["junctions"].items()) s.junctions.push_back({int(j[0].asInt()), int(j[1].asInt())});
    for (const auto& t : v["texts"].items()) s.texts.push_back(parseText(t));
    for (const auto& w : v["warnings"].items()) s.warnings.push_back(w.str());
    s.hasNetlist = v["has_netlist"].asBool();
    for (const auto& o : v["symbols"].items()) {
        SchSymbol y;
        y.inst = o["inst"].str();
        y.value = o["value"].str();
        y.symbol = o["symbol"].str();
        y.current = o["current"].str();
        y.missing = o["missing"].asBool();
        y.lines = intRows<4>(o["lines"]);
        y.rects = intRows<4>(o["rects"]);
        y.circles = intRows<4>(o["circles"]);
        y.arcs = intRows<8>(o["arcs"]);
        for (const auto& t : o["texts"].items()) y.texts.push_back(parseText(t));
        for (const auto& p : o["pins"].items())
            y.pins.push_back({int(p["x"].asInt()), int(p["y"].asInt()), int(p["order"].asInt()), int(p["net"].asInt(-1)),
                              p["name"].str(), p["current"].str()});
        // body bbox
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
        auto grow = [&](int x, int yy) { x0 = std::min(x0, x); y0 = std::min(y0, yy); x1 = std::max(x1, x); y1 = std::max(y1, yy); };
        for (auto* list : {&y.lines, &y.rects, &y.circles})
            for (const auto& l : *list) { grow(l[0], l[1]); grow(l[2], l[3]); }
        for (const auto& a : y.arcs) { grow(a[0], a[1]); grow(a[2], a[3]); }
        for (const auto& p : y.pins) grow(p.x, p.y);
        if (x0 > x1) {  // missing symbol with no pins
            x0 = x1 = y0 = y1 = 0;
        }
        y.bbox = {x0, y0, x1, y1};
        s.symbols.push_back(std::move(y));
    }
    return s;
}

static double segDist(double px, double py, double x1, double y1, double x2, double y2) {
    double dx = x2 - x1, dy = y2 - y1, L = dx * dx + dy * dy;
    double t = L > 0 ? std::clamp(((px - x1) * dx + (py - y1) * dy) / L, 0.0, 1.0) : 0.0;
    double ex = x1 + t * dx - px, ey = y1 + t * dy - py;
    return std::sqrt(ex * ex + ey * ey);
}

static Probe netProbe(const Schematic& s, int net) {
    Probe p;
    p.kind = Probe::Net;
    p.net = net;
    if (net < 0 || net >= int(s.nets.size())) { p.label = "unknown net"; return p; }
    const SchNet& n = s.nets[size_t(net)];
    p.signal = n.signal;
    if (n.ground) p.label = "ground (0 V)";
    else if (n.signal.empty()) p.label = s.hasNetlist ? "unconnected net" : "net name unknown (netlisting failed)";
    else p.label = n.signal;
    return p;
}

Probe hitTest(const Schematic& s, double x, double y, double tol) {
    // 1. wires (and pins / flags sitting on nets): voltage probe
    double best = tol;
    int bestNet = -1;
    for (const auto& w : s.wires) {
        double d = segDist(x, y, w.x1, w.y1, w.x2, w.y2);
        if (d <= best) { best = d; bestNet = w.net; }
    }
    for (const auto& f : s.flags) {
        double d = std::hypot(x - f.x, y - f.y);
        if (d <= best) { best = d; bestNet = f.net; }
    }
    int pinSym = -1, pinIdx = -1;
    for (size_t i = 0; i < s.symbols.size(); ++i)
        for (size_t k = 0; k < s.symbols[i].pins.size(); ++k) {
            const auto& p = s.symbols[i].pins[k];
            double d = std::hypot(x - p.x, y - p.y);
            if (d <= best) { best = d; bestNet = p.net; pinSym = int(i); pinIdx = int(k); }
        }
    if (bestNet >= 0) {
        Probe p = netProbe(s, bestNet);
        p.symbol = pinSym;
        p.pin = pinIdx;
        return p;
    }
    // 2. component bodies: current probe (multi-pin parts: current of the nearest pin)
    int bestSym = -1;
    double bestArea = 1e300;
    for (size_t i = 0; i < s.symbols.size(); ++i) {
        const auto& b = s.symbols[i].bbox;
        double pad = tol * 0.5;
        if (x < b[0] - pad || x > b[2] + pad || y < b[1] - pad || y > b[3] + pad) continue;
        double area = double(b[2] - b[0] + 1) * double(b[3] - b[1] + 1);
        if (area < bestArea) { bestArea = area; bestSym = int(i); }  // innermost part wins
    }
    if (bestSym < 0) return {};
    const SchSymbol& sym = s.symbols[size_t(bestSym)];
    Probe p;
    p.kind = Probe::Current;
    p.symbol = bestSym;
    if (!sym.current.empty()) {
        p.signal = sym.current;
    } else {
        double bd = 1e300;
        for (size_t k = 0; k < sym.pins.size(); ++k) {
            double d = std::hypot(x - sym.pins[k].x, y - sym.pins[k].y);
            if (!sym.pins[k].current.empty() && d < bd) { bd = d; p.pin = int(k); p.signal = sym.pins[k].current; }
        }
    }
    p.label = p.signal.empty() ? sym.inst + " (no current probe)" : p.signal;
    return p;
}

std::vector<std::array<double, 2>> arcPoints(const std::array<int, 8>& a, int segments) {
    double cx = (a[0] + a[2]) * 0.5, cy = (a[1] + a[3]) * 0.5;
    double rx = std::max(1e-9, std::fabs(a[2] - a[0]) * 0.5), ry = std::max(1e-9, std::fabs(a[3] - a[1]) * 0.5);
    double a0 = std::atan2((a[5] - cy) / ry, (a[4] - cx) / rx);
    double a1 = std::atan2((a[7] - cy) / ry, (a[6] - cx) / rx);
    // counter-clockwise on screen (y down) == decreasing angle
    while (a1 >= a0) a1 -= 2 * kPi;
    std::vector<std::array<double, 2>> pts;
    for (int i = 0; i <= segments; ++i) {
        double t = a0 + (a1 - a0) * i / segments;
        pts.push_back({cx + rx * std::cos(t), cy + ry * std::sin(t)});
    }
    return pts;
}
