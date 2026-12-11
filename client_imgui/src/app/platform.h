// OS helpers: native file dialogs, config folder. Paths are UTF-8.
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace platform {

using Filters = std::vector<std::pair<std::string, std::string>>;  // {"LTspice", "*.asc;*.net"}

std::optional<std::string> openFileDialog(const char* title, const Filters& filters, const std::string& initialDir = {});
std::optional<std::vector<std::string>> openFilesDialog(const char* title, const Filters& filters,
                                                        const std::string& initialDir = {});
std::optional<std::string> saveFileDialog(const char* title, const std::string& defaultName, const Filters& filters,
                                          const std::string& initialDir = {});
std::string configDir();  // created if missing
void openWithShell(const std::string& path);

}  // namespace platform
