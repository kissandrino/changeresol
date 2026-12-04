#include "cli.hpp"
#include "display.hpp"
#include "gui.hpp"
#include "runner.hpp"
#include "shortcut.hpp"

#include <windows.h>

#include <string>

namespace {

int handle_list_displays() {
    changeresol::attach_parent_console_if_available();
    const auto displays = changeresol::enumerate_displays();
    if (displays.empty()) {
        changeresol::write_console(L"No attached desktop displays found.\r\n", true);
        return 1;
    }

    std::wstring out;
    for (const auto& d : displays) {
        out += d.deviceName + L" - " + d.friendlyName + (d.isPrimary ? L" [Primary]" : L"") + L"\r\n";
        out += L"  Current: " + std::to_wstring(d.currentMode.width) + L"x" +
               std::to_wstring(d.currentMode.height) + L" @ " +
               std::to_wstring(d.currentMode.frequency) + L" Hz\r\n";
        out += L"  Modes:   ";
        for (size_t i = 0; i < d.modes.size(); ++i) {
            if (i > 0) {
                out += L", ";
            }
            out += std::to_wstring(d.modes[i].width) + L"x" +
                   std::to_wstring(d.modes[i].height) + L"@" +
                   std::to_wstring(d.modes[i].frequency) + L"Hz";
        }
        out += L"\r\n\r\n";
    }
    changeresol::write_console(out);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    const auto argv = changeresol::split_win32_command_line(GetCommandLineW());

    changeresol::ParsedCommand cmd;
    std::wstring err;
    if (!changeresol::parse_arguments(argv, cmd, err)) {
        const bool hasConsole = changeresol::attach_parent_console_if_available();
        if (hasConsole) {
            changeresol::write_console(L"Error: " + err + L"\r\n\r\n", true);
            changeresol::write_console(changeresol::format_help_text(), true);
        } else {
            MessageBoxW(nullptr, err.c_str(), L"ChangeResol - Argument Error", MB_ICONERROR | MB_OK);
        }
        return 1;
    }

    switch (cmd.mode) {
    case changeresol::AppMode::Gui:
        return changeresol::run_gui(hInstance, nCmdShow);

    case changeresol::AppMode::Help:
        changeresol::attach_parent_console_if_available();
        changeresol::write_console(changeresol::format_help_text());
        return 0;

    case changeresol::AppMode::ListDisplays:
        return handle_list_displays();

    case changeresol::AppMode::Create: {
        const bool hasConsole = changeresol::attach_parent_console_if_available();
        if (!changeresol::create_shortcut(cmd.create, changeresol::get_self_exe_path(), err)) {
            if (hasConsole) {
                changeresol::write_console(L"Error: " + err + L"\r\n", true);
            } else {
                MessageBoxW(nullptr, err.c_str(), L"ChangeResol - Create Error", MB_ICONERROR | MB_OK);
            }
            return 1;
        }
        if (hasConsole) {
            changeresol::write_console(L"Created shortcut: " + cmd.create.outputPath + L"\r\n");
        }
        return 0;
    }

    case changeresol::AppMode::Run: {
        const int rc = changeresol::run_session(cmd.launch, err);
        if (rc != 0 && !err.empty()) {
            if (changeresol::attach_parent_console_if_available()) {
                changeresol::write_console(L"Error: " + err + L"\r\n", true);
            } else {
                MessageBoxW(nullptr, err.c_str(), L"ChangeResol - Launch Error", MB_ICONERROR | MB_OK);
            }
        }
        return rc;
    }
    }

    return 0;
}
