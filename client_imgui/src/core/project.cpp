#include "project.h"

#include <algorithm>
#include <filesystem>
#include <regex>
#include <set>

#include "util.h"

namespace fs = std::filesystem;

static const std::set<std::string> kProjectExt = {".asc", ".asy", ".lib", ".sub", ".inc", ".cir", ".net",
                                                  ".mod", ".txt", ".pwl", ".csv", ".wav", ".bead", ".jft",
                                                  ".dio", ".bjt", ".mos", ".cap", ".ind", ".res"};
static const uintmax_t kMaxFile = 64ull << 20;

static std::string u8(const fs::path& p) { return p.u8string(); }

size_t Project::totalBytes() const {
    size_t n = 0;
    for (const auto& f : files) n += f.data.size();
    return n;
}

std::string rewriteAscIncludes(const std::string& asc, const std::string& rootUtf8,
                               const std::function<std::string(const std::string&)>& bundle) {
    static const std::regex inc(R"(^(\s*\.(?:inc|include|lib)\s+)("[^"]+"|\S+)(.*)$)", std::regex::icase);
    fs::path root = fs::u8path(rootUtf8);
    std::error_code ec;
    fs::path rootCanon = fs::weakly_canonical(root, ec);
    std::string out;
    size_t p = 0;
    while (p <= asc.size()) {
        size_t e = asc.find('\n', p);
        std::string line = asc.substr(p, e == std::string::npos ? std::string::npos : e - p);
        if (line.rfind("TEXT ", 0) == 0) {
            size_t bang = line.find('!');
            if (bang != std::string::npos) {
                std::string head = line.substr(0, bang + 1), body = line.substr(bang + 1);
                std::string cr;
                if (!body.empty() && body.back() == '\r') { cr = "\r"; body.pop_back(); }
                // multi-line directives are joined with a literal "\n" in .asc files
                std::vector<std::string> parts;
                size_t q = 0;
                while (true) {
                    size_t k = body.find("\\n", q);
                    parts.push_back(body.substr(q, k == std::string::npos ? std::string::npos : k - q));
                    if (k == std::string::npos) break;
                    q = k + 2;
                }
                for (auto& d : parts) {
                    std::smatch m;
                    if (!std::regex_match(d, m, inc)) continue;
                    std::string ref = m[2].str();
                    if (ref.size() >= 2 && ref.front() == '"') ref = ref.substr(1, ref.size() - 2);
                    fs::path rp = fs::u8path(ref);
                    fs::path cand = rp.is_absolute() ? rp : root / rp;
                    if (!fs::is_regular_file(cand, ec)) continue;
                    fs::path parent = fs::weakly_canonical(cand, ec).parent_path();
                    if (parent == rootCanon) continue;  // already in the folder
                    std::string name = bundle(u8(fs::weakly_canonical(cand, ec)));
                    if (!name.empty()) d = m[1].str() + name + m[3].str();
                }
                line = head + util::join(parts, "\\n") + cr;
            }
        }
        out += line;
        if (e == std::string::npos) break;
        out += '\n';
        p = e + 1;
    }
    return out;
}

Project collectProject(const std::string& mainPath, const std::vector<std::string>& extra) {
    Project pr;
    std::error_code ec;
    fs::path main = fs::weakly_canonical(fs::u8path(mainPath), ec);
    if (!fs::is_regular_file(main, ec)) { pr.error = "file not found: " + mainPath; return pr; }
    fs::path root = main.parent_path();
    pr.main = u8(main.filename());

    auto has = [&](const std::string& rel) {
        return std::any_of(pr.files.begin(), pr.files.end(), [&](const ProjectFile& f) {
            return util::lower(f.rel) == util::lower(rel);
        });
    };
    auto add = [&](const fs::path& p, bool bundled) -> std::string {
        std::string rel = u8(p.filename());
        for (const auto& f : pr.files)
            if (util::lower(f.rel) == util::lower(rel))
                return f.localPath == u8(p) ? rel : std::string();  // name clash: skip
        auto data = util::readFile(u8(p));
        if (!data) { pr.notes.push_back("could not read " + u8(p)); return {}; }
        pr.files.push_back({rel, u8(p), std::move(*data), bundled});
        return rel;
    };

    for (const auto& de : fs::directory_iterator(root, ec)) {
        if (!de.is_regular_file(ec)) continue;
        const fs::path& p = de.path();
        std::string ext = util::lower(u8(p.extension()));
        if (!kProjectExt.count(ext)) continue;
        if (de.file_size(ec) > kMaxFile) { pr.notes.push_back("skipped (too big): " + u8(p.filename())); continue; }
        if (ext == ".net") {
            fs::path asc = p;
            asc.replace_extension(".asc");
            if (fs::exists(asc, ec) && p != main) continue;  // stale netlist of a schematic
        }
        add(p, false);
    }
    for (const auto& x : extra) {
        fs::path p = fs::u8path(x);
        if (!has(u8(p.filename()))) {
            add(p, true);
            pr.notes.push_back("extra file: " + u8(p.filename()));
        }
    }

    if (util::lower(u8(main.extension())) == ".asc") {
        auto it = std::find_if(pr.files.begin(), pr.files.end(), [&](const ProjectFile& f) { return f.rel == pr.main; });
        if (it != pr.files.end()) {
            util::TextEnc enc;
            std::string text = util::decodeToUtf8(it->data, &enc);
            size_t idx = size_t(it - pr.files.begin());
            std::string fixed = rewriteAscIncludes(text, u8(root), [&](const std::string& abs) {
                std::string n = add(fs::u8path(abs), true);
                if (!n.empty()) pr.notes.push_back("bundled " + abs + " -> " + n);
                return n;
            });
            if (fixed != text) pr.files[idx].data = util::encodeFromUtf8(fixed, enc);
        }
    }
    std::sort(pr.files.begin(), pr.files.end(), [&](const ProjectFile& a, const ProjectFile& b) {
        if ((a.rel == pr.main) != (b.rel == pr.main)) return a.rel == pr.main;
        return a.rel < b.rel;
    });
    return pr;
}

json::Value makeSubmitPayload(const Project& p, const std::string& name, int priority, const json::Value& spec) {
    json::Value v = json::Value::object();
    v.set("name", name.empty() ? fs::u8path(p.main).stem().u8string() : name);
    v.set("main", p.main);
    v.set("priority", priority);
    json::Value files = json::Value::object();
    for (const auto& f : p.files) files.set(f.rel, util::base64Encode(f.data));
    v.set("files", files);
    v.set("spec", spec);
    return v;
}
