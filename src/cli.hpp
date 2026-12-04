#pragma once

#include "display.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace changeresol {

enum class AppMode {
    Gui,
    Run,
    Create,
    ListDisplays,
    Help,
};

struct LaunchConfig {
    std::wstring display;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t hz = 0;
    ScalingMode scaling = ScalingMode::Default;
    std::wstring target;
    std::wstring args;
    std::wstring workdir;
    std::wstring waitProcess;
    uint32_t timeoutSec = 60;
};

struct CreateConfig {
    LaunchConfig launch;
    std::wstring outputPath;
    std::wstring iconPath;
    int iconIndex = 0;
    std::wstring description;
};

struct ParsedCommand {
    AppMode mode = AppMode::Gui;
    LaunchConfig launch;
    CreateConfig create;
};

/// Splits a Win32 command line according to CommandLineToArgvW rules without importing shell32.dll.
std::vector<std::wstring> split_win32_command_line(std::wstring_view cmdLine);

/// Parses full argv (including argv[0] program name). Empty/argv[0]-only yields AppMode::Gui.
bool parse_arguments(const std::vector<std::wstring>& argv, ParsedCommand& out, std::wstring& errorOut);

/// Quotes a single argument so CommandLineToArgvW recovers the exact string.
std::wstring quote_win32_arg(std::wstring_view arg);

/// Builds the `--run ...` argument string embedded in generated .lnk shortcuts.
std::wstring build_run_arguments(const LaunchConfig& cfg);

/// Returns true if target appears to be a URI scheme (not a drive path like C:\...).
bool is_uri_target(std::wstring_view target);

/// Returns true if target matches the strict launcher URI allowlist (steam://, etc.).
bool is_allowed_uri(std::wstring_view target);

std::wstring scaling_to_string(ScalingMode scaling);
bool parse_scaling(std::wstring_view text, ScalingMode& out);

std::wstring format_help_text();
bool attach_parent_console_if_available();
void write_console(std::wstring_view text, bool isError = false);

} // namespace changeresol
