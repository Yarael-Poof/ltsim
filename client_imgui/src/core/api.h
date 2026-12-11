// Typed wrapper around the ltsim HTTP API (see docs/API.md). All calls block;
// the UI calls them from background threads.
#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "http.h"
#include "json.h"
#include "schematic.h"

template <class T>
struct Result {
    T value{};
    std::string error;
    bool ok() const { return error.empty(); }
};

struct Health {
    std::string version;
    int workers = 0;
    bool ltspiceFound = false;
    std::string ltspice;
};

struct MeasResult {
    bool hasValue = false;
    double value = 0;
    std::string text;
    bool failed = false;
};

struct RunInfo {
    int index = 0;
    std::vector<std::pair<std::string, std::string>> params;
    std::string status;  // queued | running | done | failed | cancelled
    double started = 0, finished = 0;
    std::map<std::string, MeasResult> meas;
    std::vector<std::string> errors, warnings;
    bool hasRaw = false;
    std::string message;
    double duration() const { return (started > 0 && finished > 0) ? finished - started : 0; }
    std::string param(const std::string& k) const {
        for (auto& p : params) if (p.first == k) return p.second;
        return {};
    }
};

struct JobSummary {
    std::string id, name, main, state, error;
    int priority = 0;
    double created = 0;
    int nRuns = 0;
    std::map<std::string, int> counts;
    long long rev = 0;
    int count(const char* s) const {
        auto it = counts.find(s);
        return it == counts.end() ? 0 : it->second;
    }
    int finishedRuns() const { return count("done") + count("failed") + count("cancelled"); }
    bool active() const { return state == "preparing" || state == "queued" || state == "running"; }
};

struct JobDetail : JobSummary {
    json::Value spec;
    std::vector<std::string> measNames;
    std::vector<RunInfo> runs;
    std::vector<std::string> paramNames() const;  // union over runs, in first-seen order
};

struct JobList {
    long long rev = -1;
    std::vector<JobSummary> jobs;
};

struct SignalInfo {
    std::string name, type;  // type: voltage, device_current, ...
};

struct SignalList {
    std::string plot, axis;
    bool isComplex = false;
    int nPoints = 0;
    std::vector<int> steps;
    std::vector<SignalInfo> signals;
};

struct TraceData {
    std::vector<double> re, im;  // im empty unless complex
};

struct Traces {
    std::string axis;
    bool isComplex = false;
    int nPoints = 0, decimation = 1;
    std::vector<double> x;
    std::map<std::string, TraceData> traces;
};

class Api {
public:
    explicit Api(const std::string& baseUrl) : http_(baseUrl) {}
    const HttpClient& http() const { return http_; }

    Result<Health> health() const;
    Result<JobList> listJobs(long long sinceRev = -1, double waitSec = 0) const;
    Result<JobDetail> job(const std::string& id) const;
    // payload = {"name","main","priority","files":{rel: base64},"spec":{...}}
    Result<std::string> submit(const json::Value& payload) const;
    Result<bool> cancel(const std::string& id, bool purge) const;
    Result<std::string> resultsCsv(const std::string& id) const;
    Result<std::string> baseNetlist(const std::string& id) const;
    Result<std::string> runText(const std::string& id, int run, const char* what) const;  // "log" | "net"
    Result<std::string> runRaw(const std::string& id, int run) const;
    Result<SignalList> signals(const std::string& id, int run) const;
    // payload = {"main": "x.asc", "files": {rel: base64}} (spec/name not needed)
    Result<Schematic> schematicForUpload(const json::Value& payload) const;
    Result<Schematic> jobSchematic(const std::string& id) const;
    Result<Traces> traces(const std::string& id, int run, const std::vector<std::string>& names,
                          int maxPoints) const;

private:
    template <class T, class F>
    Result<T> getJson(const std::string& path, F convert, double timeout = 30) const;
    Result<std::string> getText(const std::string& path, double timeout = 120) const;
    HttpClient http_;
};

// Converters (exposed for tests)
JobSummary parseJobSummary(const json::Value& v);
RunInfo parseRun(const json::Value& v);
