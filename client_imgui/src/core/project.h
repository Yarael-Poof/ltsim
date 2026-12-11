// Gathers the files a schematic needs and builds the submit payload.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "json.h"

struct ProjectFile {
    std::string rel;         // path on the server, relative to job root ('/' separators)
    std::string localPath;   // where it came from (UTF-8)
    std::string data;        // bytes to upload (may be rewritten for .asc)
    bool bundled = false;    // pulled in from outside the schematic folder
};

struct Project {
    std::string main;        // rel name of the schematic/netlist
    std::vector<ProjectFile> files;
    std::vector<std::string> notes;  // human-readable notes (bundled includes, skipped files)
    std::string error;
    size_t totalBytes() const;
};

// mainPath: UTF-8 path to .asc/.net/.cir. extra: additional files to upload flat.
Project collectProject(const std::string& mainPath, const std::vector<std::string>& extra = {});

json::Value makeSubmitPayload(const Project& p, const std::string& name, int priority, const json::Value& spec);

// Rewrites .include/.inc/.lib paths in an .asc's directives that point outside `root`.
// Calls `bundle(absPath)` for each, which returns the name to use. Exposed for tests.
std::string rewriteAscIncludes(const std::string& ascUtf8, const std::string& rootUtf8,
                               const std::function<std::string(const std::string&)>& bundle);
