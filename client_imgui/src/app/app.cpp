// App infrastructure and actions (drawing lives in ui_*.cpp).
#include "app.h"

#include <chrono>
#include <filesystem>

#include "../core/util.h"
#include "implot.h"
#include "platform.h"

namespace fs = std::filesystem;

App::App(bool persistSettings) : sh_(std::make_shared<Shared>()), persist_(persistSettings) {
    settingsPath_ = platform::configDir() + "/client.json";
    if (persist_) loadSettings();
    urlEdit_ = serverUrl_;
    {
        std::lock_guard<std::mutex> lk(sh_->m);
        sh_->url = serverUrl_;
    }
    std::thread(pollLoop, sh_).detach();
    ImPlot::GetStyle().FitPadding = ImVec2(0.03f, 0.08f);  // keep end markers/peaks off the plot border
}

App::~App() {
    saveSettings();
    sh_->quit = true;
    std::lock_guard<std::mutex> lk(sh_->m);
    sh_->posted.clear();
}

// ---------------------------------------------------------------------- infra
void App::post(std::function<void(App&)> f) {
    std::lock_guard<std::mutex> lk(sh_->m);
    sh_->posted.push_back(std::move(f));
}

template <class T>
void App::async(std::function<T()> work, std::function<void(T&)> then) {
    auto sh = sh_;
    std::thread([sh, work = std::move(work), then = std::move(then)]() {
        T r = work();
        std::lock_guard<std::mutex> lk(sh->m);
        if (!sh->quit) sh->posted.push_back([then, r](App&) mutable { then(r); });
    }).detach();
}

void App::runPosted() {
    std::vector<std::function<void(App&)>> q;
    {
        std::lock_guard<std::mutex> lk(sh_->m);
        q.swap(sh_->posted);
    }
    for (auto& f : q) f(*this);
}

void App::setStatus(const std::string& s, bool error) {
    status_ = s;
    statusError_ = error;
}

void App::setServer(const std::string& url) {
    std::string u = util::trim(url);
    if (u.find("://") == std::string::npos) u = "http://" + u;
    size_t hostStart = u.find("://") + 3;
    if (u.find(':', hostStart) == std::string::npos) u += ":8765";
    serverUrl_ = urlEdit_ = u;
    {
        std::lock_guard<std::mutex> lk(sh_->m);
        sh_->url = serverUrl_;
        sh_->urlGen++;
    }
    connected_ = false;
    connMsg_ = "connecting...";
    jobs_.clear();
    selJob_.clear();
    haveDetail_ = false;
    traceCache_.clear();
    traceLoading_.clear();
    signalsKey_.clear();
    selRuns_.clear();
    schJob_ = SchState{};
    schNew_.have = false;
    schNew_.key.clear();
    saveSettings();
}

// Background thread: health check, then long-poll the job list. Never touches App
// directly; everything goes through Shared::posted.
void App::pollLoop(std::shared_ptr<Shared> sh) {
    long long rev = -1;
    int gen = -1;
    bool healthy = false;
    auto postGen = [&sh](int g, std::function<void(App&)> f) {
        std::lock_guard<std::mutex> lk(sh->m);
        if (sh->quit) return;
        // drop results for a server the user has since switched away from
        sh->posted.push_back([g, f = std::move(f), sh](App& a) {
            int cur;
            {
                std::lock_guard<std::mutex> lk2(sh->m);
                cur = sh->urlGen;
            }
            if (g == cur) f(a);
        });
    };
    while (!sh->quit) {
        std::string url;
        int g;
        {
            std::lock_guard<std::mutex> lk(sh->m);
            url = sh->url;
            g = sh->urlGen;
        }
        if (g != gen) { gen = g; rev = -1; healthy = false; }
        Api api(url);
        if (!healthy) {
            auto h = api.health();
            if (!h.ok()) {
                postGen(g, [e = h.error](App& a) { a.connected_ = false; a.connMsg_ = e; });
                for (int i = 0; i < 20 && !sh->quit; ++i) {  // retry in 2 s, or sooner if URL changes
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    std::lock_guard<std::mutex> lk(sh->m);
                    if (sh->urlGen != g) break;
                }
                continue;
            }
            healthy = true;
            postGen(g, [hv = h.value](App& a) {
                a.connected_ = true;
                a.health_ = hv;
                a.connMsg_ = "";
                if (!a.schNew_.have && !a.schNew_.loading) a.requestSchematicNew();  // was offline at open
            });
        }
        auto l = api.listJobs(rev, rev < 0 ? 0 : 5);
        if (!l.ok()) {
            healthy = false;
            rev = -1;
            continue;
        }
        if (l.value.rev == rev && rev >= 0) continue;  // long-poll timed out, nothing new
        rev = l.value.rev;
        postGen(g, [jl = l.value](App& a) {
            a.jobs_ = jl.jobs;
            if (!a.selJob_.empty()) {
                bool found = false;
                for (const auto& j : a.jobs_)
                    if (j.id == a.selJob_) {
                        found = true;
                        if (j.rev != a.detailRev_) a.refreshDetail();
                    }
                if (!found) { a.selJob_.clear(); a.haveDetail_ = false; }
            }
        });
    }
}

// ------------------------------------------------------------------- settings
void App::loadSettings() {
    auto data = util::readFile(settingsPath_);
    if (!data) return;
    try {
        auto v = json::Value::parse(*data);
        if (v["server"].isString()) serverUrl_ = v["server"].asString();
        lastDir_ = v["last_dir"].str();
        maxPoints_ = int(v["max_points"].asInt(maxPoints_));
        if (v["spec"].isObject()) spec_ = Spec::fromJson(v["spec"]);
    } catch (const std::exception&) {
    }
}

void App::saveSettings() {
    if (!persist_) return;
    json::Value v = json::Value::object();
    v.set("server", serverUrl_);
    v.set("last_dir", lastDir_);
    v.set("max_points", maxPoints_);
    v.set("spec", spec_.toJson());  // editor contents survive restarts
    util::writeFile(settingsPath_, v.dump());
}

// -------------------------------------------------------------------- actions
void App::onFilesDropped(const std::vector<std::string>& paths) {
    for (const auto& p : paths) {
        std::string ext = util::lower(fs::u8path(p).extension().u8string());
        if (ext == ".asc" || ext == ".net" || ext == ".cir") {
            openSchematic(p);
        } else if (ext == ".json") {
            if (auto d = util::readFile(p)) {
                try {
                    spec_ = Spec::fromJson(json::Value::parse(*d));
                    setStatus("loaded spec " + p);
                } catch (const std::exception& e) {
                    setStatus(std::string("bad spec file: ") + e.what(), true);
                }
            }
        } else if (!schematicPath_.empty()) {
            extraFiles_.push_back(p);
            reloadProject();
        }
    }
}

void App::openSchematic(const std::string& path) {
    schMode_ = 0;
    schNew_.view.fitPending = true;
    schematicPath_ = path;
    lastDir_ = fs::u8path(path).parent_path().u8string();
    jobName_ = fs::u8path(path).stem().u8string();
    extraFiles_.clear();
    reloadProject();
}

void App::reloadProject() {
    if (schematicPath_.empty()) return;
    project_ = collectProject(schematicPath_, extraFiles_);
    if (!project_.error.empty()) setStatus(project_.error, true);
    else setStatus("loaded " + schematicPath_);
    requestSchematicNew();
}

void App::requestSchematicNew() {
    schNew_.error.clear();
    if (schematicPath_.empty() || !project_.error.empty()) return;
    if (util::lower(fs::u8path(project_.main).extension().u8string()) != ".asc") {
        schNew_.error = "netlist files have no schematic to show";
        return;
    }
    if (!connected_) { schNew_.have = false; schNew_.error = "server offline (it netlists the schematic)"; return; }
    int gen = ++schNewGen_;
    schNew_.loading = true;
    schNew_.key = std::to_string(gen);
    json::Value payload = json::Value::object();
    payload.set("main", project_.main);
    json::Value files = json::Value::object();
    for (const auto& f : project_.files) files.set(f.rel, util::base64Encode(f.data));
    payload.set("files", files);
    std::string url = serverUrl_;
    async<Result<Schematic>>([url, payload]() { return Api(url).schematicForUpload(payload); },
                             [this, gen](Result<Schematic>& r) {
                                 if (gen != schNewGen_) return;  // superseded by a newer request
                                 schNew_.loading = false;
                                 if (!r.ok()) { schNew_.error = r.error; schNew_.have = false; return; }
                                 bool keepView = schNew_.have;
                                 schNew_.sch = std::move(r.value);
                                 schNew_.have = true;
                                 if (!keepView) schNew_.view.fitPending = true;
                             });
}

void App::requestSchematicJob() {
    if (selJob_.empty() || schJob_.loading) return;
    std::string url = serverUrl_, id = selJob_;
    schJob_.loading = true;
    schJob_.key = id;
    schJob_.error.clear();
    async<Result<Schematic>>([url, id]() { return Api(url).jobSchematic(id); },
                             [this, id](Result<Schematic>& r) {
                                 schJob_.loading = false;
                                 if (id != schJob_.key) return;
                                 if (!r.ok()) { schJob_.have = false; schJob_.error = r.error; return; }
                                 schJob_.sch = std::move(r.value);
                                 schJob_.have = true;
                                 schJob_.view.fitPending = true;
                             });
}

static bool iequal(const std::string& a, const std::string& b) { return util::lower(a) == util::lower(b); }

bool App::isProbed(const std::string& signal) const {
    if (signal.empty()) return false;
    if (schMode_ == 0) {
        for (const auto& s : spec_.save)
            if (iequal(s, signal)) return true;
        return false;
    }
    for (const auto& s : selSignals_)
        if (iequal(s, signal)) return true;
    return false;
}

void App::toggleProbe(const std::string& signal) {
    if (signal.empty()) return;
    if (schMode_ == 0) {
        for (auto it = spec_.save.begin(); it != spec_.save.end(); ++it)
            if (iequal(*it, signal)) { spec_.save.erase(it); return; }
        spec_.save.push_back(signal);
        setStatus("added " + signal + " to .save");
        return;
    }
    if (selRuns_.empty() && haveDetail_)
        for (const auto& r : detail_.runs)
            if (r.hasRaw) { selRuns_.insert(r.index); break; }
    for (auto it = selSignals_.begin(); it != selSignals_.end(); ++it)
        if (iequal(*it, signal)) { selSignals_.erase(it); return; }
    for (const auto& s : signals_.signals)
        if (iequal(s.name, signal)) { selSignals_.insert(s.name); return; }
    setStatus(signal + " is not in this run's .raw (not saved?)", true);
}

void App::submit() {
    if (schematicPath_.empty() || submitting_) return;
    reloadProject();  // pick up edits made in LTspice since opening
    if (!project_.error.empty()) { submitMsg_ = project_.error; return; }
    json::Value payload = makeSubmitPayload(project_, jobName_, priority_, spec_.toJson());
    submitting_ = true;
    submitMsg_ = "uploading...";
    saveSettings();
    std::string url = serverUrl_;
    async<Result<std::string>>(
        [url, payload]() { return Api(url).submit(payload); },
        [this](Result<std::string>& r) {
            submitting_ = false;
            if (!r.ok()) {
                submitMsg_ = "submit failed: " + r.error;
                setStatus(submitMsg_, true);
                return;
            }
            submitMsg_ = "submitted job " + r.value;
            setStatus(submitMsg_);
            selectJob(r.value);
        });
}

void App::selectJob(const std::string& id) {
    if (id == selJob_) return;
    schMode_ = 1;
    selJob_ = id;
    haveDetail_ = false;
    detailRev_ = -1;
    selRuns_.clear();
    lastClickedRow_ = -1;
    signalsKey_.clear();
    sweepX_ = sweepY_ = 0;
    refreshDetail();
}

void App::refreshDetail() {
    if (selJob_.empty() || detailLoading_) return;
    detailLoading_ = true;
    std::string url = serverUrl_, id = selJob_;
    async<Result<JobDetail>>([url, id]() { return Api(url).job(id); },
                             [this, id](Result<JobDetail>& r) {
                                 detailLoading_ = false;
                                 if (id != selJob_) { refreshDetail(); return; }
                                 if (!r.ok()) { setStatus("job " + id + ": " + r.error, true); return; }
                                 bool first = !haveDetail_;
                                 detail_ = std::move(r.value);
                                 haveDetail_ = true;
                                 detailRev_ = detail_.rev;
                                 resortRows_ = true;
                                 if (first && selRuns_.empty()) {
                                     for (const auto& run : detail_.runs)
                                         if (run.hasRaw) { selRuns_.insert(run.index); break; }
                                 }
                                 for (const auto& j : jobs_)  // changed again while we fetched?
                                     if (j.id == id && j.rev != detailRev_) refreshDetail();
                             });
}

void App::cancelJob(const std::string& id, bool purge) {
    std::string url = serverUrl_;
    async<Result<bool>>([url, id, purge]() { return Api(url).cancel(id, purge); },
                        [this, id, purge](Result<bool>& r) {
                            if (!r.ok()) setStatus("cancel failed: " + r.error, true);
                            else setStatus(std::string(purge ? "deleted " : "cancelled ") + id);
                            if (purge) {
                                for (auto it = traceCache_.begin(); it != traceCache_.end();)
                                    it = it->first.rfind(id + "|", 0) == 0 ? traceCache_.erase(it) : std::next(it);
                            }
                        });
}

void App::showText(const std::string& title, std::function<Result<std::string>(const Api&)> fetch) {
    auto w = std::make_shared<TextWin>();
    w->title = title;
    texts_.push_back(w);
    std::string url = serverUrl_;
    async<Result<std::string>>([url, fetch]() { return fetch(Api(url)); },
                               [w](Result<std::string>& r) {
                                   w->loading = false;
                                   w->text = r.ok() ? r.value : "error: " + r.error;
                               });
}

void App::saveRaw(int run) {
    if (!haveDetail_) return;
    std::string def = detail_.name + "_run" + std::to_string(run) + ".raw";
    auto path = platform::saveFileDialog("Save .raw", def, {{"LTspice waveforms", "*.raw"}}, lastDir_);
    if (!path) return;
    std::string url = serverUrl_, id = selJob_, p = *path;
    setStatus("downloading " + def + "...");
    async<Result<std::string>>([url, id, run]() { return Api(url).runRaw(id, run); },
                               [this, p](Result<std::string>& r) {
                                   if (!r.ok()) { setStatus("download failed: " + r.error, true); return; }
                                   if (util::writeFile(p, r.value)) setStatus("saved " + p);
                                   else setStatus("cannot write " + p, true);
                               });
}

void App::exportCsv() {
    if (!haveDetail_) return;
    auto path = platform::saveFileDialog("Export results", detail_.name + "_results.csv", {{"CSV", "*.csv"}}, lastDir_);
    if (!path) return;
    std::string url = serverUrl_, id = selJob_, p = *path;
    async<Result<std::string>>([url, id]() { return Api(url).resultsCsv(id); },
                               [this, p](Result<std::string>& r) {
                                   if (!r.ok()) { setStatus("export failed: " + r.error, true); return; }
                                   if (util::writeFile(p, r.value)) setStatus("saved " + p);
                                   else setStatus("cannot write " + p, true);
                               });
}

void App::loadSpecFromJob() {
    if (!haveDetail_) return;
    spec_ = Spec::fromJson(detail_.spec);
    priority_ = detail_.priority;
    setStatus("loaded settings of job " + detail_.name + " into New Job");
}

void App::requestSignals(int run) {
    std::string key = selJob_ + "|" + std::to_string(run);
    if (signalsKey_ == key || signalsLoading_) return;
    signalsLoading_ = true;
    std::string url = serverUrl_, id = selJob_;
    async<Result<SignalList>>([url, id, run]() { return Api(url).signals(id, run); },
                              [this, key](Result<SignalList>& r) {
                                  signalsLoading_ = false;
                                  signalsKey_ = key;
                                  if (!r.ok()) { signals_ = SignalList{}; setStatus(r.error, true); return; }
                                  bool fresh = signals_.signals.empty();
                                  signals_ = std::move(r.value);
                                  // keep the selection where names still exist
                                  std::set<std::string> keep;
                                  for (const auto& s : signals_.signals)
                                      if (selSignals_.count(s.name)) keep.insert(s.name);
                                  selSignals_ = keep;
                                  if (fresh && selSignals_.empty() && !signals_.signals.empty()) {
                                      // start with V(out) if there is one, else the first signal
                                      std::string pick = signals_.signals.front().name;
                                      for (const auto& sg : signals_.signals)
                                          if (util::lower(sg.name) == "v(out)") pick = sg.name;
                                      selSignals_.insert(pick);
                                  }
                              });
}

void App::requestTraces() {
    if (!haveDetail_ || selSignals_.empty()) return;
    for (int run : selRuns_) {
        if (run < 0 || run >= int(detail_.runs.size()) || !detail_.runs[size_t(run)].hasRaw) continue;
        std::string rk = selJob_ + "|" + std::to_string(run);
        auto it = traceCache_.find(rk);
        std::vector<std::string> missing;
        for (const auto& s : selSignals_) {
            if (it != traceCache_.end() && it->second.sig.count(s)) continue;
            if (traceLoading_.count(rk + "|" + s)) continue;
            missing.push_back(s);
        }
        if (missing.empty()) continue;
        for (const auto& s : missing) traceLoading_.insert(rk + "|" + s);
        std::string url = serverUrl_, id = selJob_;
        int mp = maxPoints_;
        async<Result<Traces>>([url, id, run, missing, mp]() { return Api(url).traces(id, run, missing, mp); },
                              [this, rk, missing](Result<Traces>& r) {
                                  for (const auto& s : missing) traceLoading_.erase(rk + "|" + s);
                                  if (!r.ok()) { setStatus("traces: " + r.error, true); return; }
                                  RunTraces& c = traceCache_[rk];
                                  if (c.x.size() != r.value.x.size()) {  // first fetch, or maxPoints changed
                                      c.sig.clear();
                                      c.x = std::move(r.value.x);
                                  }
                                  c.axis = r.value.axis;
                                  c.isComplex = r.value.isComplex;
                                  c.decimation = r.value.decimation;
                                  for (auto& [n, d] : r.value.traces) c.sig[n] = std::move(d);
                              });
    }
}
