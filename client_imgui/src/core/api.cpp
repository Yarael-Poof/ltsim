#include "api.h"

#include <cmath>
#include <limits>

static std::string errorFrom(const HttpResponse& r) {
    if (!r.error.empty()) return r.error;
    try {
        auto v = json::Value::parse(r.body);
        if (v["error"].isString()) return "HTTP " + std::to_string(r.status) + ": " + v["error"].asString();
    } catch (const json::ParseError&) {
    }
    return "HTTP " + std::to_string(r.status);
}

static std::vector<double> numbers(const json::Value& a) {
    std::vector<double> out;
    out.reserve(a.size());
    for (const auto& v : a.items())
        out.push_back(v.isNumber() ? v.asNumber() : std::numeric_limits<double>::quiet_NaN());
    return out;
}

JobSummary parseJobSummary(const json::Value& v) {
    JobSummary j;
    j.id = v["id"].str();
    j.name = v["name"].str();
    j.main = v["main"].str();
    j.state = v["state"].str();
    j.error = v["error"].str();
    j.priority = int(v["priority"].asInt());
    j.created = v["created"].asNumber();
    j.nRuns = int(v["n_runs"].asInt());
    j.rev = v["rev"].asInt();
    const auto& c = v["counts"];
    for (size_t i = 0; i < c.keys().size(); ++i) j.counts[c.keys()[i]] = int(c.values()[i].asInt());
    return j;
}

RunInfo parseRun(const json::Value& v) {
    RunInfo r;
    r.index = int(v["index"].asInt());
    const auto& p = v["params"];
    for (size_t i = 0; i < p.keys().size(); ++i) r.params.emplace_back(p.keys()[i], p.values()[i].str());
    r.status = v["status"].str();
    r.started = v["started"].asNumber();
    r.finished = v["finished"].asNumber();
    const auto& m = v["meas"];
    for (size_t i = 0; i < m.keys().size(); ++i) {
        const auto& mv = m.values()[i];
        MeasResult mr;
        mr.hasValue = mv["value"].isNumber();
        mr.value = mv["value"].asNumber();
        mr.text = mv["text"].str();
        mr.failed = mv["failed"].asBool();
        r.meas[m.keys()[i]] = mr;
    }
    for (const auto& e : v["errors"].items()) r.errors.push_back(e.str());
    for (const auto& e : v["warnings"].items()) r.warnings.push_back(e.str());
    r.hasRaw = v["has_raw"].asBool();
    r.message = v["message"].str();
    return r;
}

std::vector<std::string> JobDetail::paramNames() const {
    std::vector<std::string> out;
    for (const auto& r : runs)
        for (const auto& p : r.params) {
            bool seen = false;
            for (auto& o : out) seen |= (o == p.first);
            if (!seen) out.push_back(p.first);
        }
    return out;
}

template <class T, class F>
Result<T> Api::getJson(const std::string& path, F convert, double timeout) const {
    Result<T> res;
    HttpResponse r = http_.get(path, timeout);
    if (!r.ok()) { res.error = errorFrom(r); return res; }
    try {
        res.value = convert(json::Value::parse(r.body));
    } catch (const std::exception& e) {
        res.error = e.what();
    }
    return res;
}

Result<std::string> Api::getText(const std::string& path, double timeout) const {
    Result<std::string> res;
    HttpResponse r = http_.get(path, timeout);
    if (!r.ok()) res.error = errorFrom(r);
    else res.value = std::move(r.body);
    return res;
}

Result<Health> Api::health() const {
    return getJson<Health>("/api/health", [](const json::Value& v) {
        Health h;
        h.version = v["version"].str();
        h.workers = int(v["workers"].asInt());
        h.ltspiceFound = v["ltspice_found"].asBool();
        std::string cmd;
        for (const auto& t : v["ltspice"].items()) cmd += (cmd.empty() ? "" : " ") + t.str();
        h.ltspice = cmd;
        return h;
    }, 5);
}

Result<JobList> Api::listJobs(long long since, double wait) const {
    std::string path = "/api/jobs";
    if (since >= 0 && wait > 0) path += "?since=" + std::to_string(since) + "&wait=" + std::to_string(int(wait));
    return getJson<JobList>(path, [](const json::Value& v) {
        JobList l;
        l.rev = v["rev"].asInt(-1);
        for (const auto& j : v["jobs"].items()) l.jobs.push_back(parseJobSummary(j));
        return l;
    }, wait + 15);
}

Result<JobDetail> Api::job(const std::string& id) const {
    return getJson<JobDetail>("/api/jobs/" + id, [](const json::Value& v) {
        JobDetail d;
        static_cast<JobSummary&>(d) = parseJobSummary(v);
        d.spec = v["spec"];
        for (const auto& m : v["meas_names"].items()) d.measNames.push_back(m.str());
        for (const auto& r : v["runs"].items()) d.runs.push_back(parseRun(r));
        return d;
    });
}

Result<std::string> Api::submit(const json::Value& payload) const {
    Result<std::string> res;
    HttpResponse r = http_.request("POST", "/api/jobs", payload.dump(), "application/json", 300);
    if (!r.ok()) { res.error = errorFrom(r); return res; }
    try {
        res.value = json::Value::parse(r.body)["id"].str();
    } catch (const std::exception& e) {
        res.error = e.what();
    }
    return res;
}

Result<bool> Api::cancel(const std::string& id, bool purge) const {
    Result<bool> res;
    HttpResponse r = http_.request("DELETE", "/api/jobs/" + id + (purge ? "?purge=1" : ""), "", "", 30);
    if (!r.ok()) res.error = errorFrom(r);
    else res.value = true;
    return res;
}

Result<std::string> Api::resultsCsv(const std::string& id) const { return getText("/api/jobs/" + id + "/results.csv"); }
Result<std::string> Api::baseNetlist(const std::string& id) const { return getText("/api/jobs/" + id + "/netlist"); }

Result<std::string> Api::runText(const std::string& id, int run, const char* what) const {
    return getText("/api/jobs/" + id + "/runs/" + std::to_string(run) + "/" + what);
}

Result<std::string> Api::runRaw(const std::string& id, int run) const {
    return getText("/api/jobs/" + id + "/runs/" + std::to_string(run) + "/raw", 600);
}

Result<SignalList> Api::signals(const std::string& id, int run) const {
    return getJson<SignalList>("/api/jobs/" + id + "/runs/" + std::to_string(run) + "/signals",
                               [](const json::Value& v) {
                                   SignalList s;
                                   s.plot = v["plot"].str();
                                   s.axis = v["axis"].str();
                                   s.isComplex = v["complex"].asBool();
                                   s.nPoints = int(v["n_points"].asInt());
                                   for (const auto& st : v["steps"].items()) s.steps.push_back(int(st.asInt()));
                                   for (const auto& g : v["signals"].items())
                                       s.signals.push_back({g["name"].str(), g["type"].str()});
                                   return s;
                               },
                               120);
}

Result<Traces> Api::traces(const std::string& id, int run, const std::vector<std::string>& names,
                           int maxPoints) const {
    std::string joined;
    for (size_t i = 0; i < names.size(); ++i) joined += (i ? ";" : "") + names[i];
    std::string path = "/api/jobs/" + id + "/runs/" + std::to_string(run) + "/traces?names=" + urlEncode(joined) +
                       "&max_points=" + std::to_string(maxPoints);
    return getJson<Traces>(path, [](const json::Value& v) {
        Traces t;
        t.axis = v["axis"].str();
        t.isComplex = v["complex"].asBool();
        t.nPoints = int(v["n_points"].asInt());
        t.decimation = int(v["decimation"].asInt(1));
        t.x = numbers(v["x"]);
        const auto& tr = v["traces"];
        for (size_t i = 0; i < tr.keys().size(); ++i) {
            const auto& d = tr.values()[i];
            TraceData td;
            if (d.isObject()) {
                td.re = numbers(d["re"]);
                td.im = numbers(d["im"]);
            } else {
                td.re = numbers(d);
            }
            t.traces[tr.keys()[i]] = std::move(td);
        }
        return t;
    }, 300);
}

Result<Schematic> Api::schematicForUpload(const json::Value& payload) const {
    Result<Schematic> res;
    HttpResponse r = http_.request("POST", "/api/schematic", payload.dump(), "application/json", 180);
    if (!r.ok()) { res.error = errorFrom(r); return res; }
    try {
        res.value = parseSchematic(json::Value::parse(r.body));
    } catch (const std::exception& e) {
        res.error = e.what();
    }
    return res;
}

Result<Schematic> Api::jobSchematic(const std::string& id) const {
    return getJson<Schematic>("/api/jobs/" + id + "/schematic", [](const json::Value& v) { return parseSchematic(v); }, 60);
}
