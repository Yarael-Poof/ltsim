// Tiny command language for driving the UI without a mouse: smoke tests and
// documentation screenshots. Steps are separated by ';', e.g.
//
//   open:/path/rc2.asc; wait:schematic; sweep:R=1k,2k,4k; meas:.meas tran vpk MAX V(out);
//   submit; wait:jobdone; select-runs:all; probe:V(out); probe:V(n001); wait:traces;
//   screenshot:shot.png; quit
//
// Commands
//   server:URL            switch server              open:PATH        open schematic (New Job)
//   wait:connected|schematic|jobs|jobdone|traces|idle  (30 s timeout -> exit code 1)
//   submit                submit the New Job         select-job:latest|ID
//   select-runs:all|0,2   select runs in Results     probe:SIG        plot SIG (Waveforms)
//   save:SIG              add to .save               sweep:NAME=a,b,c add a list sweep
//   meas:LINE             add a .meas line           param:NAME=VAL   .param override
//   mode:new|job          schematic mode             hover:X,Y        fake mouse hover (schematic units)
//   focus:WINDOW          bring a window/tab to front tab:NAME         select a New Job tab (Sweep, ...)
//   sleep:SECONDS         wait                       screenshot:PATH  write the next frame as PNG
//   echo:TEXT             print                      quit             exit (code 0 unless a step failed)
#include <cstdio>
#include <cstdlib>

#include "app.h"
#include "imgui.h"
#include "../core/util.h"

void App::runScript(const std::string& script) {
    script_.clear();
    for (auto& s : util::split(script, ';')) script_.push_back(s);
    step_ = 0;
    stepStart_ = -1;
}

std::string App::takeScreenshotRequest() {
    std::string p;
    p.swap(pendingShot_);
    return p;
}

void App::scriptTick() {
    if (step_ >= script_.size() || quit_) return;
    double now = ImGui::GetTime();
    if (stepStart_ < 0) {
        stepStart_ = now;
        std::printf("[script] %s\n", script_[step_].c_str());
        std::fflush(stdout);
    }
    const std::string& line = script_[step_];
    size_t colon = line.find(':');
    std::string cmd = util::trim(line.substr(0, colon));
    std::string arg = colon == std::string::npos ? "" : util::trim(line.substr(colon + 1));
    double el = now - stepStart_;
    auto next = [&]() { ++step_; stepStart_ = -1; };
    auto fail = [&](const std::string& why) {
        std::fprintf(stderr, "[script] FAILED at '%s': %s\n", line.c_str(), why.c_str());
        exitCode_ = 1;
        quit_ = true;
    };
    auto waitUntil = [&](bool cond, double limit = 30.0) {
        if (cond) next();
        else if (el > limit) fail("timeout");
    };

    if (cmd == "server") { setServer(arg); next(); }
    else if (cmd == "open") { openSchematic(arg); next(); }
    else if (cmd == "submit") {
        if (!connected_) return waitUntil(false);
        submit();
        selJob_.clear();  // so wait:jobdone waits for the new job
        haveDetail_ = false;
        next();
    }
    else if (cmd == "wait") {
        if (arg == "connected") waitUntil(connected_);
        else if (arg == "schematic") {
            SchState& st = schMode_ == 0 ? schNew_ : schJob_;
            if (!st.error.empty() && !st.loading && el > 1.0) return fail(st.error);
            waitUntil(st.have && !st.loading);
        }
        else if (arg == "jobs") waitUntil(!jobs_.empty());
        else if (arg == "jobdone") {
            if (!submitMsg_.empty() && submitMsg_.rfind("submit failed", 0) == 0) return fail(submitMsg_);
            waitUntil(haveDetail_ && !selJob_.empty() && !detail_.active() && !detail_.runs.empty(), 120);
        }
        else if (arg == "traces") {
            requestTraces();
            bool ready = traceLoading_.empty() && !signalsLoading_ && el > 0.3;
            for (int r : selRuns_) {
                auto it = traceCache_.find(selJob_ + "|" + std::to_string(r));
                if (it == traceCache_.end()) { ready = false; break; }
                for (const auto& s : selSignals_)
                    if (!it->second.sig.count(s)) ready = false;
            }
            waitUntil(ready);
        }
        else if (arg == "idle") waitUntil(!detailLoading_ && traceLoading_.empty() && !signalsLoading_ && !schNew_.loading && !schJob_.loading && !submitting_);
        else fail("unknown wait target");
    }
    else if (cmd == "select-job") {
        if (jobs_.empty()) return waitUntil(false);
        selectJob(arg == "latest" ? jobs_.back().id : arg);
        next();
    }
    else if (cmd == "select-runs") {
        if (!haveDetail_) return waitUntil(false);
        selRuns_.clear();
        if (arg == "all") {
            for (const auto& r : detail_.runs)
                if (r.hasRaw) selRuns_.insert(r.index);
        } else {
            for (auto& n : util::split(arg, ',')) selRuns_.insert(std::atoi(n.c_str()));
        }
        next();
    }
    else if (cmd == "probe") {
        int active = selRuns_.empty() ? -1 : *selRuns_.begin();
        std::string key = selJob_ + "|" + std::to_string(active);
        if (active >= 0 && signalsKey_ != key) requestSignals(active);  // works even if Waveforms is hidden
        if (active < 0 || signalsKey_ != key || signalsLoading_) return waitUntil(false);
        int before = int(selSignals_.size());
        int saveMode = schMode_;
        schMode_ = 1;
        if (!isProbed(arg)) toggleProbe(arg);
        schMode_ = saveMode;
        if (int(selSignals_.size()) == before && !isProbed(arg)) return fail(arg + " not in .raw");
        next();
    }
    else if (cmd == "save") { spec_.save.push_back(arg); next(); }
    else if (cmd == "meas") { spec_.meas.push_back(arg); next(); }
    else if (cmd == "param") {
        size_t eq = arg.find('=');
        spec_.params.push_back({arg.substr(0, eq), eq == std::string::npos ? "" : arg.substr(eq + 1), true});
        next();
    }
    else if (cmd == "sweep") {
        size_t eq = arg.find('=');
        SweepVar v;
        v.name = arg.substr(0, eq);
        v.kind = SweepVar::List;
        v.list = eq == std::string::npos ? "" : arg.substr(eq + 1);
        spec_.sweep.push_back(v);
        next();
    }
    else if (cmd == "mode") { schMode_ = arg == "job" ? 1 : 0; next(); }
    else if (cmd == "hover") {
        auto xy = util::split(arg, ',');
        if (xy.size() == 2) {
            schForceHover_ = true;
            schHoverX_ = std::atof(xy[0].c_str());
            schHoverY_ = std::atof(xy[1].c_str());
        } else {
            schForceHover_ = false;
        }
        next();
    }
    else if (cmd == "focus") { ImGui::SetWindowFocus(arg.c_str()); next(); }
    else if (cmd == "tab") { wantTab_ = arg; next(); }
    else if (cmd == "sleep") waitUntil(el >= std::atof(arg.c_str()), 1e9);
    else if (cmd == "screenshot") {
        if (el < 0.25) return;  // let a few frames settle (layout, fonts)
        pendingShot_ = arg;
        next();
    }
    else if (cmd == "echo") { std::printf("%s\n", arg.c_str()); next(); }
    else if (cmd == "quit") { quit_ = true; next(); }
    else fail("unknown command");
}
