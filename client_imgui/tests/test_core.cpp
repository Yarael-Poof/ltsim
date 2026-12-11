// Tests for the portable client core. Usage: test_core <server_url> <scratch_dir> <fixtures_dir>
// (run_tests.sh starts the Python server with the fake LTspice and builds this.)
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

#include "../src/core/api.h"
#include "../src/core/project.h"
#include "../src/core/spec.h"
#include "../src/core/util.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (c) ++g_pass;                                                        \
        else { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } \
    } while (0)
#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        auto _a = (a); auto _b = (b);                                                      \
        if (_a == _b) ++g_pass;                                                            \
        else { ++g_fail; std::printf("FAIL %s:%d  %s != %s\n", __FILE__, __LINE__, #a, #b); } \
    } while (0)

namespace fs = std::filesystem;

static void testJson() {
    auto v = json::Value::parse(R"({"a":[1,2.5,-3e2,true,null,"x°\n"],"b":{"c":"d"},"e":NaN})");
    CHECK_EQ(v["a"].size(), size_t(6));
    CHECK_EQ(v["a"][2].asNumber(), -300.0);
    CHECK_EQ(v["a"][5].asString(), std::string("x\xc2\xb0\n"));
    CHECK(v["a"][4].isNull());
    CHECK(v["e"].isNull());
    CHECK_EQ(v["b"]["c"].str(), std::string("d"));
    CHECK(v["missing"]["deeper"].isNull());
    auto r = json::Value::parse(v.dump());
    CHECK_EQ(r.dump(), v.dump());
    bool threw = false;
    try { json::Value::parse("{\"a\":}"); } catch (const json::ParseError&) { threw = true; }
    CHECK(threw);
}

static void testUtil() {
    CHECK_EQ(util::base64Encode("Man"), std::string("TWFu"));
    CHECK_EQ(util::base64Encode("Ma"), std::string("TWE="));
    CHECK_EQ(util::base64Encode("M"), std::string("TQ=="));
    CHECK(std::fabs(*util::parseSpiceNumber("4.7u") - 4.7e-6) < 1e-18);
    CHECK_EQ(*util::parseSpiceNumber("1meg"), 1e6);
    CHECK_EQ(*util::parseSpiceNumber("10kOhm"), 1e4);
    CHECK(!util::parseSpiceNumber("abc"));
    std::string u16 = util::encodeFromUtf8("Version 4 \xc2\xb5", util::TextEnc::Utf16Le);
    CHECK(util::detectEncoding(u16) == util::TextEnc::Utf16Le);
    CHECK_EQ(util::decodeToUtf8(u16), std::string("Version 4 \xc2\xb5"));
    CHECK(util::detectEncoding("plain \xb5 latin") == util::TextEnc::Latin1);
}

static void testSpec() {
    AnalysisForm a;
    a.tranStop = "10m";
    CHECK_EQ(a.line(), std::string(".tran 10m"));
    a.tranMaxStep = "1u";
    a.tranStartup = true;
    CHECK_EQ(a.line(), std::string(".tran 0 10m 0 1u startup"));
    a.type = AnalysisForm::Ac;
    CHECK_EQ(a.line(), std::string(".ac dec 100 1 1meg"));

    MeasForm m;
    m.name = "vpk"; m.from = "1m";
    CHECK_EQ(m.line(), std::string(".meas tran vpk MAX V(out) FROM=1m"));
    m.func = MeasForm::TrigTarg; m.name = "tr";
    CHECK_EQ(m.line(), std::string(".meas tran tr TRIG V(out) VAL=0.1 RISE=1 TARG V(out) VAL=0.9 RISE=1"));

    Spec s;
    s.overrideAnalysis = true;
    s.analysis.tranStop = "5m";
    s.options[0].enabled = true;
    s.options[0].value = "gear";
    for (auto& o : s.options) if (o.key == "noopiter") o.enabled = true;
    s.save = {"V(out)", " "};
    s.meas = {".meas tran vpk MAX V(out)"};
    s.params = {{"Vin", "12", true}, {"off", "1", false}};
    SweepVar a1; a1.name = "Rload"; a1.list = "1k,2k, 3k";
    SweepVar a2; a2.name = "Cc"; a2.kind = SweepVar::Dec; a2.start = "1p"; a2.stop = "1n"; a2.step = "5";
    SweepVar a3; a3.name = "k"; a3.kind = SweepVar::Lin; a3.start = "0"; a3.stop = "1"; a3.step = "0.25";
    s.sweep = {a1, a2, a3};
    std::string err;
    CHECK_EQ(s.runCount(&err), 3 * 16 * 5);
    s.sweepZip = true;
    CHECK_EQ(s.runCount(&err), -1);
    s.sweepZip = false;

    json::Value j = s.toJson();
    CHECK_EQ(j["analysis"].str(), std::string(".tran 5m"));
    CHECK_EQ(j["options"]["method"].str(), std::string("gear"));
    CHECK(j["options"]["noopiter"].asBool());
    CHECK(!j["options"].find("reltol"));
    CHECK_EQ(j["save"].size(), size_t(1));
    CHECK(!j["params"].find("off"));
    CHECK_EQ(j["sweep"]["vars"]["Rload"][2].str(), std::string("3k"));
    CHECK_EQ(j["sweep"]["vars"]["Cc"]["per_decade"].asNumber(), 5.0);

    Spec back = Spec::fromJson(j);
    CHECK_EQ(back.toJson()["sweep"].dump(), j["sweep"].dump());
    CHECK_EQ(back.toJson()["options"].dump(), j["options"].dump());
    CHECK_EQ(back.runCount(&err), 240);
}

static void testProject(const fs::path& scratch) {
    fs::path proj = scratch / "proj", ext = scratch / "models";
    fs::create_directories(proj);
    fs::create_directories(ext);
    util::writeFile((ext / "opamp.lib").u8string(), "* model\n");
    util::writeFile((proj / "local.lib").u8string(), "* local\n");
    util::writeFile((proj / "amp.net").u8string(), "stale");
    util::writeFile((proj / "notes.docx").u8string(), "ignored");
    std::string asc = "Version 4\r\nSHEET 1 880 680\r\nTEXT 0 0 Left 2 !.param Rload=1k\\n.include ../models/opamp.lib\\n.lib local.lib\r\n";
    util::writeFile((proj / "amp.asc").u8string(), util::encodeFromUtf8(asc, util::TextEnc::Utf16Le));

    Project p = collectProject((proj / "amp.asc").u8string());
    CHECK(p.error.empty());
    CHECK_EQ(p.main, std::string("amp.asc"));
    std::vector<std::string> rels;
    for (auto& f : p.files) rels.push_back(f.rel);
    CHECK_EQ(util::join(rels, ","), std::string("amp.asc,local.lib,opamp.lib"));
    std::string newAsc = util::decodeToUtf8(p.files[0].data);
    CHECK(newAsc.find("!.param Rload=1k\\n.include opamp.lib\\n.lib local.lib\r\n") != std::string::npos);
    CHECK(util::detectEncoding(p.files[0].data) == util::TextEnc::Utf16Le);
}

static void testServer(const std::string& url, const fs::path& scratch) {
    Api api(url);
    auto h = api.health();
    CHECK(h.ok());
    CHECK(h.value.workers == 4);

    Spec s;
    s.meas = {".meas tran vpk MAX V(out)"};
    s.save = {"V(out)"};
    SweepVar v;
    v.name = "Rload";
    v.list = "1k, 2k, 666, 4k";
    s.sweep = {v};
    Project p = collectProject((scratch / "proj" / "amp.asc").u8string());
    auto sub = api.submit(makeSubmitPayload(p, "cpp-test", 3, s.toJson()));
    CHECK(sub.ok());
    std::string id = sub.value;

    // long-poll until finished
    long long rev = -1;
    JobSummary js;
    auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30)) {
        auto l = api.listJobs(rev, 5);
        if (!l.ok()) { std::printf("list error %s\n", l.error.c_str()); break; }
        rev = l.value.rev;
        for (auto& j : l.value.jobs) if (j.id == id) js = j;
        if (!js.active() && !js.id.empty()) break;
    }
    CHECK_EQ(js.state, std::string("partial"));
    CHECK_EQ(js.nRuns, 4);
    CHECK_EQ(js.count("failed"), 1);

    auto d = api.job(id);
    CHECK(d.ok());
    CHECK_EQ(d.value.measNames.size(), size_t(1));
    CHECK_EQ(d.value.runs[1].param("Rload"), std::string("2k"));
    CHECK(d.value.runs[1].meas["vpk"].hasValue);
    CHECK(std::fabs(d.value.runs[1].meas["vpk"].value - 2.0) < 1e-4);
    CHECK_EQ(d.value.runs[2].status, std::string("failed"));
    CHECK_EQ(d.value.paramNames().size(), size_t(1));
    CHECK_EQ(d.value.spec["meas"][0].str(), std::string(".meas tran vpk MAX V(out)"));

    auto sig = api.signals(id, 0);
    CHECK(sig.ok());
    CHECK_EQ(sig.value.signals.size(), size_t(3));
    CHECK_EQ(sig.value.axis, std::string("time"));

    auto tr = api.traces(id, 3, {"V(out)", "I(R1)"}, 50);
    CHECK(tr.ok());
    CHECK(tr.value.x.size() <= 50);
    CHECK_EQ(tr.value.traces.size(), size_t(2));
    double mx = 0;
    for (double y : tr.value.traces["V(out)"].re) mx = std::max(mx, y);
    CHECK(std::fabs(mx - 4.0) < 0.1);

    auto csv = api.resultsCsv(id);
    CHECK(csv.ok() && csv.value.rfind("run,status,Rload,vpk,message", 0) == 0);
    auto log = api.runText(id, 0, "log");
    CHECK(log.ok() && log.value.find("vpk:") != std::string::npos);
    auto net = api.runText(id, 3, "net");
    CHECK(net.ok() && net.value.find(".param Rload=4k") != std::string::npos);
    auto raw = api.runRaw(id, 0);
    CHECK(raw.ok() && raw.value.size() > 1000);

    auto bad = api.job("nope");
    CHECK(!bad.ok() && bad.error.find("404") != std::string::npos);
    CHECK(api.cancel(id, true).ok());
    CHECK(!api.job(id).ok());

    Api dead("http://127.0.0.1:1");
    auto e = dead.health();
    CHECK(!e.ok());
    CHECK(!Api("https://x").health().ok());
}

static void testSchematic(const std::string& url, const fs::path& fixtures) {
    Api api(url);
    Project p = collectProject((fixtures / "rc2" / "rc2.asc").u8string(), {(fixtures / "rc2" / "rc2.fakenet").u8string()});
    json::Value payload = json::Value::object();
    payload.set("main", p.main);
    json::Value files = json::Value::object();
    for (auto& f : p.files) files.set(f.rel, util::base64Encode(f.data));
    payload.set("files", files);
    auto r = api.schematicForUpload(payload);
    CHECK(r.ok());
    const Schematic& s = r.value;
    CHECK(s.hasNetlist);
    CHECK_EQ(s.symbols.size(), size_t(5));
    CHECK(s.warnings.empty());

    Probe w = hitTest(s, 20, 81, 4);  // on the R1-C1 wire
    CHECK(w.kind == Probe::Net);
    CHECK_EQ(w.signal, std::string("V(n001)"));
    Probe g = hitTest(s, 64, 144, 4);  // C1's grounded pin
    CHECK(g.kind == Probe::Net && g.signal.empty() && g.label.find("ground") == 0);
    Probe body = hitTest(s, 64, 112, 4);  // between C1's plates... on its lead wire? x=64 is the lead
    CHECK(body.kind == Probe::Current);
    CHECK_EQ(body.signal, std::string("I(C1)"));
    Probe r1 = hitTest(s, -56, 70, 4);  // R1 zigzag
    CHECK_EQ(r1.signal, std::string("I(R1)"));
    Probe none = hitTest(s, 600, 600, 4);
    CHECK(none.kind == Probe::None);
    Probe pin = hitTest(s, -160, 158, 4);  // V1 minus pin / ground flag
    CHECK(pin.kind == Probe::Net && s.nets[size_t(pin.net)].ground);

    std::array<int, 8> arc{0, 8, 80, 88, 64, 16, 64, 80};
    auto pts = arcPoints(arc, 8);
    CHECK(std::fabs(pts.front()[0] - 64) < 1e-6 && std::fabs(pts.front()[1] - 16) < 1e-6);
    CHECK(std::fabs(pts.back()[0] - 64) < 1e-6 && std::fabs(pts.back()[1] - 80) < 1e-6);
    CHECK(pts[4][0] < 10);  // passes the left side

    auto bad = api.schematicForUpload(json::Value::parse(R"({"main":"x.net","files":{"x.net":""}})"));
    CHECK(!bad.ok() && bad.error.find("400") != std::string::npos);
}

int main(int argc, char** argv) {
    testJson();
    testUtil();
    testSpec();
    fs::path scratch = argc > 2 ? fs::path(argv[2]) : fs::temp_directory_path() / "ltsim_cpp_test";
    testProject(scratch);
    if (argc > 1) testServer(argv[1], scratch);
    if (argc > 3) testSchematic(argv[1], argv[3]);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
