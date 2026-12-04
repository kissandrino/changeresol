#pragma once

#include "cli.hpp"

#include <string>

namespace changeresol {

struct ImportedTarget {
    std::wstring target;
    std::wstring args;
    std::wstring workdir;
    std::wstring iconPath;
    int iconIndex = 0;
    std::wstring displayName;
    std::wstring suggestedWaitProcess;
};

/// Returns the full path to the running executable.
std::wstring get_self_exe_path();

/// Parses the contents of a Windows .url Internet Shortcut (such as Steam desktop shortcuts).
bool parse_internet_shortcut_content(
    const std::wstring& content,
    const std::wstring& fileStem,
    ImportedTarget& out);

/// Imports metadata from an .exe, .url, or .lnk file for prefilling GUI fields.
bool import_target_file(const std::wstring& filePath, ImportedTarget& out, std::wstring& errorOut);

/// Creates a Windows .lnk shortcut pointing to selfExePath with `--run` arguments.
bool create_shortcut(const CreateConfig& cfg, const std::wstring& selfExePath, std::wstring& errorOut);

} // namespace changeresol
