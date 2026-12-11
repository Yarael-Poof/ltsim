// ltsim client application: state, background work and all ImGui windows.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../core/api.h"
#include "../core/project.h"
#include "../core/spec.h"

class App;

// State shared with detached background threads. Threads hold a shared_ptr to it,
// never a pointer to App, so they can safely outlive the window.
struct Shared {
    std::mutex m;
    std::vector<std::function<void(App&)>> posted;  // run on the UI thread
    std::string url;
    int urlGen = 0;
    std::atomic<bool> quit{false};
};

struct RunTraces {  // cached waveform data of one run
    std::string axis;
    bool isComplex = false;
    int decimation = 1;
    std::vector<double> x;
    std::map<std::string, TraceData> sig;
};

class App {
public:
    explicit App(bool persistSettings = true);  // false: ignore and don't write client.json (scripted runs)
    ~App();
    void frame();                                      // once per frame, inside NewFrame/Render
    void onFilesDropped(const std::vector<std::string>& paths);

    // Automation (used for screenshots / smoke tests), see automation.cpp for the commands.
    void runScript(const std::string& script);
    bool wantQuit() const { return quit_; }
    int exitCode() const { return exitCode_; }
    bool scripting() const { return step_ < script_.size(); }
    std::string takeScreenshotRequest();  // host writes the frame it just rendered to this path

private:
    // ---------------------------------------------------------------- infra
    void post(std::function<void(App&)> f);
    void runPosted();
    template <class T>
    void async(std::function<T()> work, std::function<void(T&)> then);
    void setServer(const std::string& url);
    static void pollLoop(std::shared_ptr<Shared> sh);
    void loadSettings();
    void saveSettings();
    void setStatus(const std::string& s, bool error = false);
    Api api() const { return Api(serverUrl_); }

    // ---------------------------------------------------------------- actions
    void openSchematic(const std::string& path);
    void reloadProject();
    void submit();
    void selectJob(const std::string& id);
    void refreshDetail();
    void cancelJob(const std::string& id, bool purge);
    void showText(const std::string& title, std::function<Result<std::string>(const Api&)> fetch);
    void saveRaw(int run);
    void exportCsv();
    void loadSpecFromJob();
    void requestTraces();
    void requestSignals(int run);

    void requestSchematicNew();
    void requestSchematicJob();
    void toggleProbe(const std::string& signal);
    bool isProbed(const std::string& signal) const;
    void scriptTick();

    // ---------------------------------------------------------------- windows
    void drawSchematic();
    void drawDockspace();
    void drawMenuBar();
    void drawNewJob();
    void drawNewJobAnalysis();
    void drawNewJobSolver();
    void drawNewJobSignals();
    void drawNewJobMeasure();
    void drawNewJobParams();
    void drawNewJobSweep();
    void drawNewJobAdvanced();
    void drawQueue();
    void drawResults();
    void drawWaveforms();
    void drawSweepPlot();
    void drawTextWindows();

    std::shared_ptr<Shared> sh_;
    std::string settingsPath_;
    std::string serverUrl_ = "http://localhost:8765";
    std::string urlEdit_;
    std::string lastDir_;
    bool firstFrame_ = true;
    int focusWavesIn_ = 0;

    // server state (UI thread)
    bool connected_ = false;
    std::string connMsg_ = "connecting...";
    Health health_;
    std::vector<JobSummary> jobs_;

    // selected job
    std::string selJob_;
    JobDetail detail_;
    bool haveDetail_ = false;
    long long detailRev_ = -1;
    bool detailLoading_ = false;
    std::vector<int> rowOrder_;  // results table order
    bool resortRows_ = true;
    std::set<int> selRuns_;
    int lastClickedRow_ = -1;

    // new-job editor
    std::string schematicPath_;
    Project project_;
    std::vector<std::string> extraFiles_;
    std::string jobName_;
    int priority_ = 0;
    Spec spec_;
    MeasForm measForm_;
    std::string newSave_;
    std::string newDirective_;
    std::string wantTab_;  // select this New Job tab next frame (automation)
    std::string submitMsg_;
    bool submitting_ = false;

    // waveforms
    std::string signalsKey_;  // "job|run" the signal list belongs to
    SignalList signals_;
    bool signalsLoading_ = false;
    std::string signalFilter_;
    std::set<std::string> selSignals_;
    std::map<std::string, RunTraces> traceCache_;  // key "job|run"
    std::set<std::string> traceLoading_;           // key "job|run|signal"
    int maxPoints_ = 20000;
    bool bodePhase_ = true;
    std::string lastPlotSig_, lastBodeSig_;

    // sweep plot
    int sweepX_ = 0, sweepY_ = 0;
    bool sweepLogX_ = false, sweepLogY_ = false;

    // text viewers
    struct TextWin {
        std::string title, text;
        bool open = true, loading = true;
    };
    std::vector<std::shared_ptr<TextWin>> texts_;

    // schematic view
    struct SchView {
        double cx = 0, cy = 0, scale = 1;
        bool fitPending = true;
    };
    struct SchState {
        Schematic sch;
        bool have = false, loading = false;
        std::string error, key;  // key: job id, or generation of the new-job project
        SchView view;
    };
    SchState schNew_, schJob_;
    int schMode_ = 0;  // 0 = new job (probes go to .save), 1 = selected job (probes go to Waveforms)
    int schNewGen_ = 0;
    bool schForceHover_ = false;
    double schHoverX_ = 0, schHoverY_ = 0;

    std::string status_;
    bool statusError_ = false;

    // automation
    bool persist_ = true;
    std::vector<std::string> script_;
    size_t step_ = 0;
    double stepStart_ = 0;
    std::string pendingShot_;
    bool quit_ = false;
    int exitCode_ = 0;
};
