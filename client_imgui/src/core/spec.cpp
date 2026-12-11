#include "spec.h"

#include <cmath>

#include "util.h"

using util::trim;

// ------------------------------------------------------------------ analysis
std::string AnalysisForm::line() const {
    static const char* acKinds[] = {"dec", "oct", "lin"};
    auto t = [](const std::string& s) { return trim(s); };
    switch (type) {
        case Tran: {
            std::string l = ".tran ";
            if (!t(tranMaxStep).empty())
                l += "0 " + t(tranStop) + " " + (t(tranStart).empty() ? "0" : t(tranStart)) + " " + t(tranMaxStep);
            else if (!t(tranStart).empty() && t(tranStart) != "0")
                l += "0 " + t(tranStop) + " " + t(tranStart);
            else
                l += t(tranStop);
            if (tranStartup) l += " startup";
            if (tranUic) l += " uic";
            if (tranSteady) l += " steady";
            return l;
        }
        case Ac:
            return ".ac " + std::string(acKinds[acSweep % 3]) + " " + t(acPoints) + " " + t(acStart) + " " + t(acStop);
        case Noise:
            return ".noise " + t(noiseOut) + " " + t(noiseSrc) + " " + acKinds[acSweep % 3] + " " + t(acPoints) + " " +
                   t(acStart) + " " + t(acStop);
        case Dc:
            return ".dc " + t(dcSource) + " " + t(dcStart) + " " + t(dcStop) + " " + t(dcStep);
        case Op: return ".op";
        case Tf: return ".tf " + t(tfOut) + " " + t(tfSrc);
        default: return t(custom);
    }
}

// --------------------------------------------------------------------- meas
const char* const MeasForm::kFuncNames[] = {"MAX", "MIN", "AVG", "RMS", "PP", "INTEG", "FIND ... AT", "TRIG / TARG", "FIND ... WHEN"};

std::string MeasForm::line() const {
    static const char* an[] = {"tran", "ac", "dc"};
    static const char* edge[] = {"RISE", "FALL", "CROSS"};
    std::string l = ".meas " + std::string(an[analysis % 3]) + " " + trim(name) + " ";
    auto range = [&]() {
        std::string r;
        if (!trim(from).empty()) r += " FROM=" + trim(from);
        if (!trim(to).empty()) r += " TO=" + trim(to);
        return r;
    };
    switch (func) {
        case Max: return l + "MAX " + trim(expr) + range();
        case Min: return l + "MIN " + trim(expr) + range();
        case Avg: return l + "AVG " + trim(expr) + range();
        case Rms: return l + "RMS " + trim(expr) + range();
        case Pp: return l + "PP " + trim(expr) + range();
        case Integ: return l + "INTEG " + trim(expr) + range();
        case FindAt: return l + "FIND " + trim(expr) + " AT=" + trim(at);
        case When:
            return l + "FIND " + trim(expr) + " WHEN " + trim(trigExpr) + "=" + trim(trigVal) + " " +
                   edge[trigEdge % 3] + "=" + trim(trigNum);
        case TrigTarg:
            return l + "TRIG " + trim(trigExpr) + " VAL=" + trim(trigVal) + " " + edge[trigEdge % 3] + "=" +
                   trim(trigNum) + " TARG " + trim(targExpr) + " VAL=" + trim(targVal) + " " + edge[targEdge % 3] +
                   "=" + trim(targNum);
    }
    return l;
}

// -------------------------------------------------------------------- sweep
int SweepVar::count(std::string* err) const {
    auto fail = [&](const std::string& m) { if (err) *err = trim(name) + ": " + m; return -1; };
    if (trim(name).empty()) return fail("missing name");
    if (kind == List) {
        int n = int(util::split(list, ',').size());
        return n ? n : fail("empty list");
    }
    auto a = util::parseSpiceNumber(start), b = util::parseSpiceNumber(stop), s = util::parseSpiceNumber(step);
    if (!a || !b) return fail("bad start/stop");
    if (!s) return fail("bad step/count");
    switch (kind) {
        case Lin:
            if (*s == 0 || (*b - *a) / *s < 0) return fail("step has wrong sign or is zero");
            return int(std::floor((*b - *a) / *s + 1e-9)) + 1;
        case Dec:
            if (*a <= 0 || *b <= 0 || *s <= 0) return fail("log sweep needs positive values");
            return int(std::floor(std::log10(*b / *a) * *s + 1e-9)) + 1;
        case Count:
            if (*s < 1) return fail("count must be >= 1");
            return int(*s);
    }
    return fail("bad kind");
}

json::Value SweepVar::toJson() const {
    if (kind == List) {
        json::Value a = json::Value::array();
        for (auto& v : util::split(list, ',')) a.push(v);
        return a;
    }
    json::Value o = json::Value::object();
    o.set("start", trim(start));
    o.set("stop", trim(stop));
    if (kind == Lin) o.set("step", trim(step));
    else if (kind == Dec) o.set("per_decade", util::parseSpiceNumber(step).value_or(10));
    else o.set("n", int(util::parseSpiceNumber(step).value_or(1)));
    return o;
}

// --------------------------------------------------------------------- spec
const std::vector<OptionInfo>& standardOptions() {
    static const std::vector<OptionInfo> v = {
        {"method", "modtrap", "Integration: trap, modtrap or gear", false},
        {"reltol", "0.001", "Relative error tolerance", false},
        {"abstol", "1e-12", "Absolute current tolerance", false},
        {"vntol", "1e-6", "Absolute voltage tolerance", false},
        {"chgtol", "1e-14", "Absolute charge tolerance", false},
        {"gmin", "1e-12", "Minimum conductance across junctions", false},
        {"cshunt", "0", "Capacitance added from every node to ground", false},
        {"trtol", "1", "Truncation error over-estimation factor", false},
        {"itl1", "100", "DC iteration limit", false},
        {"itl4", "10", "Transient iteration limit per timepoint", false},
        {"maxstep", "", "Maximum timestep (alternative to .tran Tmax)", false},
        {"plotwinsize", "300", "Waveform compression window; 0 disables compression", false},
        {"numdgt", "6", "Digits in .raw (>6 writes doubles)", false},
        {"measdgt", "6", "Digits in .meas results", false},
        {"temp", "27", "Circuit temperature, C", false},
        {"noopiter", "", "Skip direct Newton op iteration, go to gmin stepping", true},
        {"gminsteps", "25", "Gmin steps; 0 disables", false},
        {"srcsteps", "25", "Source steps; 0 disables", false},
    };
    return v;
}

Spec::Spec() {
    for (const auto& o : standardOptions()) options.push_back({o.key, o.deflt, false});
}

json::Value Spec::toJson() const {
    json::Value s = json::Value::object();
    if (overrideAnalysis && !trim(analysis.line()).empty()) s.set("analysis", analysis.line());
    json::Value opts = json::Value::object();
    for (const auto& o : options) {
        if (!o.enabled || trim(o.key).empty()) continue;
        if (trim(o.value).empty()) opts.set(trim(o.key), true);
        else opts.set(trim(o.key), trim(o.value));
    }
    if (opts.size()) s.set("options", opts);
    auto list = [&](const char* key, const std::vector<std::string>& v) {
        json::Value a = json::Value::array();
        for (const auto& x : v)
            if (!trim(x).empty()) a.push(trim(x));
        if (a.size()) s.set(key, a);
    };
    list("save", save);
    list("meas", meas);
    auto kv = [&](const char* key, const std::vector<KeyValue>& v) {
        json::Value o = json::Value::object();
        for (const auto& x : v)
            if (x.enabled && !trim(x.key).empty()) o.set(trim(x.key), trim(x.value));
        if (o.size()) s.set(key, o);
    };
    kv("params", params);
    kv("values", values);
    list("directives", directives);
    if (!sweep.empty()) {
        json::Value sw = json::Value::object();
        sw.set("mode", sweepZip ? "zip" : "grid");
        json::Value vars = json::Value::object();
        for (const auto& v : sweep) vars.set(trim(v.name), v.toJson());
        sw.set("vars", vars);
        s.set("sweep", sw);
    }
    if (stripStep == 1) s.set("strip_step", true);
    if (stripStep == 2) s.set("strip_step", false);
    if (timeoutSec > 0) s.set("timeout_s", timeoutSec);
    return s;
}

static std::string valueStr(const json::Value& v) {
    if (v.isString()) return v.asString();
    if (v.isNumber()) return util::fmtNumber(v.asNumber());
    if (v.isBool()) return v.asBool() ? "" : "0";
    return "";
}

Spec Spec::fromJson(const json::Value& v) {
    Spec s;
    if (v["analysis"].isString()) {
        s.overrideAnalysis = true;
        s.analysis.type = AnalysisForm::Custom;
        s.analysis.custom = v["analysis"].asString();
    }
    const auto& o = v["options"];
    for (size_t i = 0; i < o.keys().size(); ++i) {
        bool found = false;
        for (auto& kv : s.options)
            if (util::lower(kv.key) == util::lower(o.keys()[i])) {
                kv.enabled = !(o.values()[i].isBool() && !o.values()[i].asBool());
                kv.value = valueStr(o.values()[i]);
                found = true;
            }
        if (!found) s.options.push_back({o.keys()[i], valueStr(o.values()[i]), true});
    }
    for (const auto& x : v["save"].items()) s.save.push_back(x.str());
    for (const auto& x : v["meas"].items()) s.meas.push_back(x.str());
    for (const auto& x : v["directives"].items()) s.directives.push_back(x.str());
    const auto& p = v["params"];
    for (size_t i = 0; i < p.keys().size(); ++i) s.params.push_back({p.keys()[i], valueStr(p.values()[i]), true});
    const auto& c = v["values"];
    for (size_t i = 0; i < c.keys().size(); ++i) s.values.push_back({c.keys()[i], valueStr(c.values()[i]), true});
    const auto& sw = v["sweep"];
    s.sweepZip = sw["mode"].str() == "zip";
    const auto& vars = sw["vars"];
    for (size_t i = 0; i < vars.keys().size(); ++i) {
        SweepVar sv;
        sv.name = vars.keys()[i];
        const auto& d = vars.values()[i];
        const json::Value& lst = d.isArray() ? d : d["list"];
        if (lst.isArray()) {
            std::vector<std::string> items;
            for (const auto& x : lst.items()) items.push_back(valueStr(x));
            sv.kind = SweepVar::List;
            sv.list = util::join(items, ", ");
        } else {
            sv.start = valueStr(d["start"]);
            sv.stop = valueStr(d["stop"]);
            if (d.find("step")) { sv.kind = SweepVar::Lin; sv.step = valueStr(d["step"]); }
            else if (d.find("per_decade")) { sv.kind = SweepVar::Dec; sv.step = valueStr(d["per_decade"]); }
            else { sv.kind = SweepVar::Count; sv.step = valueStr(d["n"]); }
        }
        s.sweep.push_back(sv);
    }
    if (v["strip_step"].isBool()) s.stripStep = v["strip_step"].asBool() ? 1 : 2;
    s.timeoutSec = v["timeout_s"].asNumber();
    return s;
}

int Spec::runCount(std::string* err) const {
    if (sweep.empty()) return 1;
    long long total = sweepZip ? -1 : 1;
    for (const auto& v : sweep) {
        int n = v.count(err);
        if (n < 0) return -1;
        if (sweepZip) {
            if (total >= 0 && total != n) {
                if (err) *err = "zip sweep: all variables need the same number of values";
                return -1;
            }
            total = n;
        } else {
            total *= n;
            if (total > 20000) {
                if (err) *err = "more than 20000 runs";
                return -1;
            }
        }
    }
    return int(total);
}
