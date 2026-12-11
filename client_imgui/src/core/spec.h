// Job spec model edited by the UI, plus builders for analysis and .meas lines.
// toJson() produces exactly the "spec" object of docs/API.md (also usable with
// `ltsim_cli.py submit --spec file.json`).
#pragma once
#include <string>
#include <vector>

#include "json.h"

struct KeyValue {
    std::string key, value;
    bool enabled = true;
};

// ---------------------------------------------------------------- analysis
struct AnalysisForm {
    enum Type { Tran, Ac, Dc, Op, Noise, Tf, Custom };
    int type = Tran;
    // .tran
    std::string tranStop = "10m", tranStart = "0", tranMaxStep = "";
    bool tranStartup = false, tranUic = false, tranSteady = false;
    // .ac / .noise
    int acSweep = 0;  // 0 dec, 1 oct, 2 lin
    std::string acPoints = "100", acStart = "1", acStop = "1meg";
    std::string noiseOut = "V(out)", noiseSrc = "V1";
    // .dc
    std::string dcSource = "V1", dcStart = "0", dcStop = "5", dcStep = "0.1";
    // .tf
    std::string tfOut = "V(out)", tfSrc = "V1";
    std::string custom;

    std::string line() const;
};

// ---------------------------------------------------------------- .meas
struct MeasForm {
    enum Func { Max, Min, Avg, Rms, Pp, Integ, FindAt, TrigTarg, When };
    static const char* const kFuncNames[];
    std::string name = "m1";
    int analysis = 0;  // 0 tran, 1 ac, 2 dc
    int func = Max;
    std::string expr = "V(out)";
    std::string from, to, at;
    // TRIG/TARG and WHEN
    std::string trigExpr = "V(out)", trigVal = "0.1";
    int trigEdge = 0;  // 0 RISE, 1 FALL, 2 CROSS
    std::string trigNum = "1";
    std::string targExpr = "V(out)", targVal = "0.9";
    int targEdge = 0;
    std::string targNum = "1";

    std::string line() const;
};

// ---------------------------------------------------------------- sweep
struct SweepVar {
    enum Kind { List, Lin, Dec, Count };
    std::string name = "Rload";
    int kind = List;
    std::string list = "1k, 10k, 100k";
    std::string start = "1k", stop = "100k", step = "10";  // step | per-decade | count

    int count(std::string* err) const;  // number of values; -1 + err on problem
    json::Value toJson() const;
};

struct Spec {
    bool overrideAnalysis = false;
    AnalysisForm analysis;
    std::vector<KeyValue> options;  // solver options; value "" => bare flag
    std::vector<std::string> save;
    std::vector<std::string> meas;
    std::vector<KeyValue> params;
    std::vector<KeyValue> values;  // component value overrides, R1 -> 10k
    std::vector<std::string> directives;
    bool sweepZip = false;
    std::vector<SweepVar> sweep;
    int stripStep = 0;  // 0 auto, 1 always, 2 never
    double timeoutSec = 0;

    Spec();  // fills the standard solver option list (all disabled)
    json::Value toJson() const;
    static Spec fromJson(const json::Value& v);  // best effort; unknown analysis -> Custom
    int runCount(std::string* err) const;
};

// Standard LTspice .options shown in the solver panel.
struct OptionInfo {
    const char* key;
    const char* deflt;  // LTspice default, for display
    const char* help;
    bool isFlag;
};
const std::vector<OptionInfo>& standardOptions();
