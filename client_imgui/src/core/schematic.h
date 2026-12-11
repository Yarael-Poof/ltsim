// Schematic geometry as served by /api/schematic and /api/jobs/{id}/schematic,
// plus hit-testing (what is under the mouse, and which signal it probes).
#pragma once
#include <array>
#include <string>
#include <vector>

#include "json.h"

enum class TextAlign { Left, Right, Top, Bottom, Center };

struct SchText {
    int x = 0, y = 0, size = 2;
    TextAlign align = TextAlign::Left;
    std::string text;
    bool directive = false;
};

struct SchPin {
    int x = 0, y = 0, order = 0, net = -1;
    std::string name, current;
};

struct SchSymbol {
    std::string inst, value, symbol, current;
    bool missing = false;
    std::vector<std::array<int, 4>> lines, rects, circles;
    std::vector<std::array<int, 8>> arcs;  // ellipse bbox, start point, end point
    std::vector<SchText> texts;
    std::vector<SchPin> pins;
    std::array<int, 4> bbox{};  // of the drawn body and pins
};

struct SchNet {
    std::string name, signal;  // signal empty for ground / unknown
    bool ground = false;
};

struct SchWire {
    int x1, y1, x2, y2, net;
};

struct SchFlag {
    int x, y, net;
    std::string name;
    bool ground;
};

struct Schematic {
    std::array<int, 4> bbox{0, 0, 100, 100};
    std::vector<SchWire> wires;
    std::vector<SchNet> nets;
    std::vector<SchFlag> flags;
    std::vector<SchSymbol> symbols;
    std::vector<SchText> texts;
    std::vector<std::array<int, 2>> junctions;
    std::vector<std::string> warnings;
    bool hasNetlist = false;
};

Schematic parseSchematic(const json::Value& v);

struct Probe {
    enum Kind { None, Net, Current } kind = None;
    int net = -1, symbol = -1, pin = -1;
    std::string signal;  // e.g. V(n001), I(R1), Ic(Q1); empty if not probe-able
    std::string label;   // tooltip text
};

// x, y in schematic units; tol = pick radius in schematic units.
Probe hitTest(const Schematic& s, double x, double y, double tol);

// Points approximating an LTspice ARC (counter-clockwise on screen from start to end).
std::vector<std::array<double, 2>> arcPoints(const std::array<int, 8>& a, int segments = 32);
