#include "cli.hpp"
#include "display.hpp"
#include "shortcut.hpp"

#include <windows.h>
#include <shellapi.h>

#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void test_quoting_and_splitting_roundtrip() {
    const std::vector<std::wstring> inputs = {
        L"simple",
        L"has spaces",
        L"C:\\Program Files\\Counter-Strike 2\\",
        L"arg with \"quotes\" inside",
        L"trailing\\backslash\\",
        L"mixed\\\"slashes",
        L"",
        L"steam://rungameid/730",
        L"-novid -tickrate 128 +exec \"autoexec.cfg\"",
    };

    std::wstring cmdLine = L"\"C:\\Tools\\ChangeResol\\changeresol.exe\"";
    for (const auto& s : inputs) {
        cmdLine.push_back(L' ');
        cmdLine += changeresol::quote_win32_arg(s);
    }

    // Compare our pure C++ splitter directly against Win32 CommandLineToArgvW.
    int winArgc = 0;
    LPWSTR* winArgv = CommandLineToArgvW(cmdLine.c_str(), &winArgc);
    CHECK(winArgv != nullptr);
    const auto customArgv = changeresol::split_win32_command_line(cmdLine);

    CHECK(static_cast<size_t>(winArgc) == inputs.size() + 1);
    CHECK(customArgv.size() == inputs.size() + 1);
    if (winArgv && customArgv.size() == inputs.size() + 1 && static_cast<size_t>(winArgc) == inputs.size() + 1) {
        CHECK(customArgv[0] == winArgv[0]);
        for (size_t i = 0; i < inputs.size(); ++i) {
            CHECK(std::wstring(winArgv[i + 1]) == inputs[i]);
            CHECK(customArgv[i + 1] == inputs[i]);
        }
    }
    if (winArgv) {
        LocalFree(winArgv);
    }
}

void test_cli_parsing() {
    changeresol::ParsedCommand cmd;
    std::wstring err;

    // 1. Empty -> GUI
    CHECK(changeresol::parse_arguments({L"changeresol.exe"}, cmd, err));
    CHECK(cmd.mode == changeresol::AppMode::Gui);

    // 2. --help
    CHECK(changeresol::parse_arguments({L"changeresol.exe", L"--help"}, cmd, err));
    CHECK(cmd.mode == changeresol::AppMode::Help);

    // 3. --list-displays
    CHECK(changeresol::parse_arguments({L"changeresol.exe", L"--list-displays"}, cmd, err));
    CHECK(cmd.mode == changeresol::AppMode::ListDisplays);

    // 4. --run CS2 Steam config + round-trip build_run_arguments
    const std::vector<std::wstring> runArgs = {
        L"changeresol.exe",
        L"--run",
        L"--display", L"\\\\.\\DISPLAY1",
        L"--width", L"1280",
        L"--height", L"960",
        L"--hz", L"240",
        L"--scaling", L"stretch",
        L"--target", L"steam://rungameid/730",
        L"--args", L"-novid -high",
        L"--wait-process", L"cs2.exe",
        L"--timeout", L"90",
    };
    CHECK(changeresol::parse_arguments(runArgs, cmd, err));
    CHECK(cmd.mode == changeresol::AppMode::Run);
    CHECK(cmd.launch.display == L"\\\\.\\DISPLAY1");
    CHECK(cmd.launch.width == 1280);
    CHECK(cmd.launch.height == 960);
    CHECK(cmd.launch.hz == 240);
    CHECK(cmd.launch.scaling == changeresol::ScalingMode::Stretch);
    CHECK(cmd.launch.target == L"steam://rungameid/730");
    CHECK(cmd.launch.args == L"-novid -high");
    CHECK(cmd.launch.waitProcess == L"cs2.exe");
    CHECK(cmd.launch.timeoutSec == 90);

    const std::wstring built = changeresol::build_run_arguments(cmd.launch);
    const auto reparsedVec = changeresol::split_win32_command_line(L"changeresol.exe " + built);
    changeresol::ParsedCommand reparsed;
    CHECK(changeresol::parse_arguments(reparsedVec, reparsed, err));
    CHECK(reparsed.launch.width == 1280);
    CHECK(reparsed.launch.height == 960);
    CHECK(reparsed.launch.hz == 240);
    CHECK(reparsed.launch.scaling == changeresol::ScalingMode::Stretch);
    CHECK(reparsed.launch.target == L"steam://rungameid/730");
    CHECK(reparsed.launch.args == L"-novid -high");
    CHECK(reparsed.launch.waitProcess == L"cs2.exe");
    CHECK(reparsed.launch.timeoutSec == 90);

    // 5. --create with --icon path,index
    CHECK(changeresol::parse_arguments({
        L"changeresol.exe", L"--create",
        L"--width", L"1920", L"--height", L"1080",
        L"--target", L"C:\\Games\\game.exe",
        L"--output", L"C:\\Users\\Test\\Desktop\\Game.lnk",
        L"--icon", L"C:\\Games\\icons.dll,2",
    }, cmd, err));
    CHECK(cmd.mode == changeresol::AppMode::Create);
    CHECK(cmd.create.iconPath == L"C:\\Games\\icons.dll");
    CHECK(cmd.create.iconIndex == 2);

    // 6. Error cases
    CHECK(!changeresol::parse_arguments({L"changeresol.exe", L"--run", L"--width", L"1280"}, cmd, err));
    CHECK(!changeresol::parse_arguments({L"changeresol.exe", L"--run", L"--width", L"0", L"--height", L"960", L"--target", L"a.exe"}, cmd, err));
    CHECK(!changeresol::parse_arguments({L"changeresol.exe", L"--run", L"--width", L"1280", L"--height", L"960", L"--scaling", L"invalid", L"--target", L"a.exe"}, cmd, err));
    CHECK(!changeresol::parse_arguments({L"changeresol.exe", L"--create", L"--width", L"1280", L"--height", L"960", L"--target", L"a.exe"}, cmd, err));
    CHECK(!changeresol::parse_arguments({L"changeresol.exe", L"--run", L"--width", L"1280", L"--height", L"960", L"--target", L"javascript:alert(1)"}, cmd, err));
    CHECK(!changeresol::parse_arguments({L"changeresol.exe", L"--unknown-flag"}, cmd, err));
}

void test_uri_allowlist() {
    CHECK(!changeresol::is_uri_target(L"C:\\Program Files (x86)\\Steam\\steam.exe"));
    CHECK(!changeresol::is_uri_target(L"\\\\server\\share\\app.exe"));
    CHECK(changeresol::is_uri_target(L"steam://rungameid/730"));
    CHECK(changeresol::is_uri_target(L"javascript:alert(1)"));

    CHECK(changeresol::is_allowed_uri(L"steam://rungameid/730"));
    CHECK(changeresol::is_allowed_uri(L"STEAM://launch/570"));
    CHECK(changeresol::is_allowed_uri(L"com.epicgames.launcher://apps/fn"));
    CHECK(!changeresol::is_allowed_uri(L"steam://"));
    CHECK(!changeresol::is_allowed_uri(L"javascript:alert(1)"));
    CHECK(!changeresol::is_allowed_uri(L"ms-msdt:/id"));
    CHECK(!changeresol::is_allowed_uri(L"http://example.com"));
}

void test_select_best_mode() {
    const std::vector<changeresol::DisplayMode> modes = {
        {2560, 1440, 240},
        {2560, 1440, 144},
        {2560, 1440, 60},
        {1280, 960, 240},
        {1280, 960, 144},
        {1280, 960, 60},
        {1024, 768, 120},
    };
    const changeresol::DisplayMode cur240{2560, 1440, 240};
    const changeresol::DisplayMode cur144{2560, 1440, 144};

    // Exact match
    auto m1 = changeresol::select_best_mode(modes, cur240, 1280, 960, 144);
    CHECK(m1.has_value() && m1->frequency == 144);

    // Exact miss
    auto m2 = changeresol::select_best_mode(modes, cur240, 1280, 960, 165);
    CHECK(!m2.has_value());

    // Auto Hz prefers current Hz when available
    auto m3 = changeresol::select_best_mode(modes, cur144, 1280, 960, 0);
    CHECK(m3.has_value() && m3->frequency == 144);

    // Auto Hz falls back to highest available Hz when current Hz is unsupported at target resolution
    auto m4 = changeresol::select_best_mode(modes, cur240, 1024, 768, 0);
    CHECK(m4.has_value() && m4->frequency == 120);
}

void test_internet_shortcut_parsing() {
    const std::wstring urlFile =
        L"[{000214A0-0000-0000-C000-000000000046}]\r\n"
        L"Prop3=19,11\r\n"
        L"[InternetShortcut]\r\n"
        L"IDList=\r\n"
        L"IconIndex=0\r\n"
        L"URL=steam://rungameid/730\r\n"
        L"IconFile=C:\\Program Files (x86)\\Steam\\steam\\games\\cs2.ico\r\n";

    changeresol::ImportedTarget imported;
    CHECK(changeresol::parse_internet_shortcut_content(urlFile, L"Counter-Strike 2", imported));
    CHECK(imported.target == L"steam://rungameid/730");
    CHECK(imported.iconPath == L"C:\\Program Files (x86)\\Steam\\steam\\games\\cs2.ico");
    CHECK(imported.iconIndex == 0);
    CHECK(imported.displayName == L"Counter-Strike 2");
    CHECK(imported.suggestedWaitProcess == L"cs2.exe");

    changeresol::ImportedTarget invalid;
    CHECK(!changeresol::parse_internet_shortcut_content(L"[Other]\r\nURL=steam://rungameid/730\r\n", L"bad", invalid));
}

} // namespace

int main() {
    test_quoting_and_splitting_roundtrip();
    test_cli_parsing();
    test_uri_allowlist();
    test_select_best_mode();
    test_internet_shortcut_parsing();

    if (g_failures == 0) {
        std::cout << "All ChangeResol unit tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " test check(s) failed.\n";
    return 1;
}
