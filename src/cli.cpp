#include "cli.hpp"

#include <windows.h>

#include <array>
#include <cwctype>

namespace changeresol {

namespace {

bool iequals(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

bool istarts_with(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

bool parse_uint32_strict(std::wstring_view text, uint32_t minVal, uint32_t maxVal, uint32_t& out) {
    if (text.empty()) {
        return false;
    }
    uint64_t val = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') {
            return false;
        }
        val = val * 10 + static_cast<uint64_t>(ch - L'0');
        if (val > maxVal) {
            return false;
        }
    }
    if (val < minVal) {
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

bool parse_icon_spec(std::wstring_view spec, std::wstring& pathOut, int& indexOut) {
    const size_t comma = spec.rfind(L',');
    if (comma != std::wstring_view::npos && comma + 1 < spec.size()) {
        std::wstring_view idxStr = spec.substr(comma + 1);
        bool validInt = true;
        size_t start = 0;
        if (idxStr[0] == L'-') {
            start = 1;
        }
        if (start >= idxStr.size()) {
            validInt = false;
        }
        for (size_t i = start; i < idxStr.size() && validInt; ++i) {
            if (idxStr[i] < L'0' || idxStr[i] > L'9') {
                validInt = false;
            }
        }
        if (validInt) {
            pathOut = std::wstring(spec.substr(0, comma));
            indexOut = std::stoi(std::wstring(idxStr));
            return true;
        }
    }
    pathOut = std::wstring(spec);
    indexOut = 0;
    return true;
}

} // namespace

std::vector<std::wstring> split_win32_command_line(std::wstring_view cmdLine) {
    std::vector<std::wstring> args;
    size_t i = 0;
    const size_t n = cmdLine.size();

    while (i < n) {
        while (i < n && (cmdLine[i] == L' ' || cmdLine[i] == L'\t')) {
            ++i;
        }
        if (i >= n) {
            break;
        }

        // First argument (program name) follows slightly simpler quoting rules in Win32.
        const bool isExeName = args.empty();
        std::wstring current;
        bool inQuotes = false;

        while (i < n) {
            const wchar_t ch = cmdLine[i];
            if (isExeName) {
                if (ch == L'"') {
                    inQuotes = !inQuotes;
                    ++i;
                    continue;
                }
                if (!inQuotes && (ch == L' ' || ch == L'\t')) {
                    break;
                }
                current.push_back(ch);
                ++i;
            } else {
                if (!inQuotes && (ch == L' ' || ch == L'\t')) {
                    break;
                }
                if (ch == L'\\') {
                    size_t bsCount = 0;
                    while (i < n && cmdLine[i] == L'\\') {
                        ++bsCount;
                        ++i;
                    }
                    if (i < n && cmdLine[i] == L'"') {
                        current.append(bsCount / 2, L'\\');
                        if ((bsCount % 2) == 1) {
                            current.push_back(L'"');
                            ++i;
                        } else {
                            // Unescaped quote toggles quote state (handle doubled quotes "" inside quotes).
                            if (inQuotes && i + 1 < n && cmdLine[i + 1] == L'"') {
                                current.push_back(L'"');
                                i += 2;
                            } else {
                                inQuotes = !inQuotes;
                                ++i;
                            }
                        }
                    } else {
                        current.append(bsCount, L'\\');
                    }
                    continue;
                }
                if (ch == L'"') {
                    if (inQuotes && i + 1 < n && cmdLine[i + 1] == L'"') {
                        current.push_back(L'"');
                        i += 2;
                    } else {
                        inQuotes = !inQuotes;
                        ++i;
                    }
                    continue;
                }
                current.push_back(ch);
                ++i;
            }
        }

        args.push_back(std::move(current));
    }

    return args;
}

bool is_uri_target(std::wstring_view target) {
    if (target.empty()) {
        return false;
    }
    // Windows drive path (C:\... or C:/...) or UNC path (\\server\...)
    if (target.size() >= 2 && std::iswalpha(target[0]) && target[1] == L':') {
        return false;
    }
    if (target.size() >= 2 && target[0] == L'\\' && target[1] == L'\\') {
        return false;
    }
    const size_t colon = target.find(L':');
    if (colon == std::wstring_view::npos || colon == 0) {
        return false;
    }
    for (size_t i = 0; i < colon; ++i) {
        const wchar_t ch = target[i];
        if (!std::iswalnum(ch) && ch != L'+' && ch != L'-' && ch != L'.') {
            return false;
        }
    }
    return true;
}

bool is_allowed_uri(std::wstring_view target) {
    static constexpr std::array<std::wstring_view, 7> kAllowedPrefixes = {
        L"steam://",
        L"com.epicgames.launcher://",
        L"battlenet://",
        L"uplay://",
        L"origin://",
        L"ea://",
        L"xbox://",
    };

    for (const auto prefix : kAllowedPrefixes) {
        if (istarts_with(target, prefix) && target.size() > prefix.size()) {
            return true;
        }
    }
    return false;
}

std::wstring scaling_to_string(ScalingMode scaling) {
    switch (scaling) {
    case ScalingMode::Stretch:
        return L"stretch";
    case ScalingMode::Center:
        return L"center";
    case ScalingMode::Default:
    default:
        return L"default";
    }
}

bool parse_scaling(std::wstring_view text, ScalingMode& out) {
    if (iequals(text, L"default")) {
        out = ScalingMode::Default;
        return true;
    }
    if (iequals(text, L"stretch")) {
        out = ScalingMode::Stretch;
        return true;
    }
    if (iequals(text, L"center")) {
        out = ScalingMode::Center;
        return true;
    }
    return false;
}

std::wstring quote_win32_arg(std::wstring_view arg) {
    if (arg.empty()) {
        return L"\"\"";
    }
    const bool needsQuotes = arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
    if (!needsQuotes) {
        return std::wstring(arg);
    }

    std::wstring out;
    out.reserve(arg.size() + 4);
    out.push_back(L'"');

    size_t backslashes = 0;
    for (const wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(ch);
            backslashes = 0;
        }
    }

    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::wstring build_run_arguments(const LaunchConfig& cfg) {
    std::wstring cmd = L"--run";

    auto append_kv = [&cmd](std::wstring_view key, std::wstring_view value) {
        cmd.push_back(L' ');
        cmd.append(key);
        cmd.push_back(L' ');
        cmd.append(quote_win32_arg(value));
    };

    if (!cfg.display.empty()) {
        append_kv(L"--display", cfg.display);
    }
    append_kv(L"--width", std::to_wstring(cfg.width));
    append_kv(L"--height", std::to_wstring(cfg.height));
    if (cfg.hz > 0) {
        append_kv(L"--hz", std::to_wstring(cfg.hz));
    }
    if (cfg.scaling != ScalingMode::Default) {
        append_kv(L"--scaling", scaling_to_string(cfg.scaling));
    }
    append_kv(L"--target", cfg.target);
    if (!cfg.args.empty()) {
        append_kv(L"--args", cfg.args);
    }
    if (!cfg.workdir.empty()) {
        append_kv(L"--workdir", cfg.workdir);
    }
    if (!cfg.waitProcess.empty()) {
        append_kv(L"--wait-process", cfg.waitProcess);
    }
    if (cfg.timeoutSec != 60) {
        append_kv(L"--timeout", std::to_wstring(cfg.timeoutSec));
    }

    return cmd;
}

bool parse_arguments(const std::vector<std::wstring>& argv, ParsedCommand& out, std::wstring& errorOut) {
    out = ParsedCommand{};
    if (argv.size() <= 1) {
        out.mode = AppMode::Gui;
        return true;
    }

    bool modeSet = false;
    auto set_mode = [&](AppMode m) -> bool {
        if (modeSet && out.mode != m) {
            errorOut = L"Conflicting mode flags specified (choose one of --run, --create, --list-displays, --help).";
            return false;
        }
        out.mode = m;
        modeSet = true;
        return true;
    };

    LaunchConfig launch;
    CreateConfig create;

    for (size_t i = 1; i < argv.size(); ++i) {
        const std::wstring& arg = argv[i];
        auto next_val = [&](std::wstring_view flagName) -> const std::wstring* {
            if (i + 1 >= argv.size()) {
                errorOut = L"Missing value for flag " + std::wstring(flagName) + L".";
                return nullptr;
            }
            return &argv[++i];
        };

        if (arg == L"--help" || arg == L"-h" || arg == L"/?") {
            out.mode = AppMode::Help;
            return true;
        }
        if (arg == L"--list-displays") {
            if (!set_mode(AppMode::ListDisplays)) return false;
            continue;
        }
        if (arg == L"--run") {
            if (!set_mode(AppMode::Run)) return false;
            continue;
        }
        if (arg == L"--create") {
            if (!set_mode(AppMode::Create)) return false;
            continue;
        }
        if (arg == L"--display") {
            const auto* v = next_val(arg);
            if (!v) return false;
            launch.display = *v;
            continue;
        }
        if (arg == L"--width") {
            const auto* v = next_val(arg);
            if (!v) return false;
            if (!parse_uint32_strict(*v, 1, 16384, launch.width)) {
                errorOut = L"Invalid --width value: " + *v;
                return false;
            }
            continue;
        }
        if (arg == L"--height") {
            const auto* v = next_val(arg);
            if (!v) return false;
            if (!parse_uint32_strict(*v, 1, 16384, launch.height)) {
                errorOut = L"Invalid --height value: " + *v;
                return false;
            }
            continue;
        }
        if (arg == L"--hz") {
            const auto* v = next_val(arg);
            if (!v) return false;
            if (!parse_uint32_strict(*v, 0, 1000, launch.hz)) {
                errorOut = L"Invalid --hz value: " + *v;
                return false;
            }
            continue;
        }
        if (arg == L"--scaling") {
            const auto* v = next_val(arg);
            if (!v) return false;
            if (!parse_scaling(*v, launch.scaling)) {
                errorOut = L"Invalid --scaling value (expected default, stretch, or center): " + *v;
                return false;
            }
            continue;
        }
        if (arg == L"--target") {
            const auto* v = next_val(arg);
            if (!v) return false;
            launch.target = *v;
            continue;
        }
        if (arg == L"--args") {
            const auto* v = next_val(arg);
            if (!v) return false;
            launch.args = *v;
            continue;
        }
        if (arg == L"--workdir") {
            const auto* v = next_val(arg);
            if (!v) return false;
            launch.workdir = *v;
            continue;
        }
        if (arg == L"--wait-process") {
            const auto* v = next_val(arg);
            if (!v) return false;
            launch.waitProcess = *v;
            continue;
        }
        if (arg == L"--timeout") {
            const auto* v = next_val(arg);
            if (!v) return false;
            if (!parse_uint32_strict(*v, 1, 3600, launch.timeoutSec)) {
                errorOut = L"Invalid --timeout value (expected 1..3600 seconds): " + *v;
                return false;
            }
            continue;
        }
        if (arg == L"--output") {
            const auto* v = next_val(arg);
            if (!v) return false;
            create.outputPath = *v;
            continue;
        }
        if (arg == L"--icon") {
            const auto* v = next_val(arg);
            if (!v) return false;
            parse_icon_spec(*v, create.iconPath, create.iconIndex);
            continue;
        }
        if (arg == L"--description") {
            const auto* v = next_val(arg);
            if (!v) return false;
            create.description = *v;
            continue;
        }

        errorOut = L"Unknown argument: " + arg;
        return false;
    }

    if (!modeSet) {
        errorOut = L"No mode specified. Run without arguments for GUI, or pass --run / --create / --list-displays / --help.";
        return false;
    }

    if (out.mode == AppMode::Run || out.mode == AppMode::Create) {
        if (launch.width == 0 || launch.height == 0) {
            errorOut = L"--width and --height are required.";
            return false;
        }
        if (launch.target.empty()) {
            errorOut = L"--target is required.";
            return false;
        }
        if (is_uri_target(launch.target) && !is_allowed_uri(launch.target)) {
            errorOut = L"Disallowed or unsupported URI scheme in --target: " + launch.target;
            return false;
        }
    }

    if (out.mode == AppMode::Create && create.outputPath.empty()) {
        errorOut = L"--output is required for --create.";
        return false;
    }

    out.launch = launch;
    create.launch = std::move(launch);
    out.create = std::move(create);
    return true;
}

std::wstring format_help_text() {
    return
        L"ChangeResol v1.0.0 - Zero-overhead resolution wrapper & shortcut creator\r\n"
        L"\r\n"
        L"Usage:\r\n"
        L"  changeresol.exe                        Open configuration GUI\r\n"
        L"  changeresol.exe --list-displays        List monitors and supported modes\r\n"
        L"  changeresol.exe --create <options>     Create a .lnk shortcut\r\n"
        L"  changeresol.exe --run <options>        Switch resolution, run app, restore on exit\r\n"
        L"\r\n"
        L"Options:\r\n"
        L"  --display <name>        Target monitor (e.g. \\\\.\\DISPLAY1; default: primary)\r\n"
        L"  --width <px>            Target horizontal resolution (required for --run/--create)\r\n"
        L"  --height <px>           Target vertical resolution (required for --run/--create)\r\n"
        L"  --hz <rate>             Refresh rate in Hz (0 or omitted = best available)\r\n"
        L"  --scaling <mode>        default | stretch | center (default: default)\r\n"
        L"  --target <path|uri>     Executable path or launcher URI (e.g. steam://rungameid/730)\r\n"
        L"  --args <string>         Arguments passed to target application\r\n"
        L"  --workdir <dir>         Working directory for target application\r\n"
        L"  --wait-process <exe>    Process name to wait for (required for Steam/URI games, e.g. cs2.exe)\r\n"
        L"  --timeout <sec>         Wait-process startup timeout in seconds (1..3600, default: 60)\r\n"
        L"  --output <path.lnk>     Output .lnk shortcut path (required for --create)\r\n"
        L"  --icon <path[,idx]>     Shortcut icon path and optional index (for --create)\r\n"
        L"  --description <text>    Shortcut description (for --create)\r\n";
}

bool attach_parent_console_if_available() {
    return AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
}

void write_console(std::wstring_view text, bool isError) {
    HANDLE h = GetStdHandle(isError ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    if (h == nullptr || h == INVALID_HANDLE_VALUE) {
        return;
    }

    DWORD mode = 0;
    if (GetConsoleMode(h, &mode)) {
        DWORD written = 0;
        WriteConsoleW(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        return;
    }

    // Redirected pipe / file output: emit UTF-8.
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return;
    }
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), needed, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

} // namespace changeresol
