#include "gui.hpp"

#include "cli.hpp"
#include "display.hpp"
#include "resource.hpp"
#include "shortcut.hpp"

#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace changeresol {

namespace {

enum ControlId : int {
    IDC_GRP_TARGET = 1001,
    IDC_EDIT_TARGET = 1002,
    IDC_BTN_BROWSE_TARGET = 1003,
    IDC_EDIT_ARGS = 1004,
    IDC_EDIT_WAITPROC = 1005,
    IDC_BTN_PICK_WAITPROC = 1006,
    IDC_EDIT_TIMEOUT = 1007,

    IDC_GRP_DISPLAY = 1010,
    IDC_COMBO_MONITOR = 1011,
    IDC_COMBO_RES = 1012,
    IDC_COMBO_HZ = 1013,
    IDC_COMBO_SCALING = 1014,

    IDC_GRP_OUTPUT = 1020,
    IDC_EDIT_NAME = 1021,
    IDC_EDIT_FOLDER = 1022,
    IDC_BTN_BROWSE_FOLDER = 1023,
    IDC_EDIT_ICON = 1024,
    IDC_BTN_BROWSE_ICON = 1025,

    IDC_BTN_TEST_RES = 1030,
    IDC_BTN_CREATE = 1031,
    IDC_BTN_CLOSE = 1032,
};

constexpr UINT_PTR kTestTimerId = 1;
constexpr int kBaseWidth = 600;
constexpr int kBaseHeight = 475;

int scale_px(int px, UINT dpi) noexcept {
    return MulDiv(px, static_cast<int>(dpi), 96);
}

std::wstring get_window_text(HWND hwnd) {
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return {};
    }
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, text.data(), len + 1);
    text.resize(static_cast<size_t>(std::max(0, copied)));
    return text;
}

std::wstring get_desktop_folder() {
    PWSTR rawPath = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &rawPath)) && rawPath) {
        result = rawPath;
        CoTaskMemFree(rawPath);
    }
    return result;
}

std::wstring sanitize_filename(std::wstring name) {
    for (wchar_t& ch : name) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') {
            ch = L'_';
        }
    }
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) {
        name.pop_back();
    }
    return name;
}

struct ResolutionPair {
    uint32_t width = 0;
    uint32_t height = 0;
    bool operator==(const ResolutionPair&) const noexcept = default;
};

struct GuiState {
    HINSTANCE hInstance = nullptr;
    HWND hwnd = nullptr;
    HFONT hFont = nullptr;
    UINT dpi = 96;

    std::vector<DisplayInfo> displays;
    std::vector<ResolutionPair> currentResolutions;
    std::vector<uint32_t> currentHzOptions;

    // Handles
    HWND grpTarget{}, lblTarget{}, editTarget{}, btnBrowseTarget{};
    HWND lblArgs{}, editArgs{};
    HWND lblWait{}, editWait{}, btnPickWait{}, lblTimeout{}, editTimeout{};

    HWND grpDisplay{}, lblMonitor{}, comboMonitor{};
    HWND lblRes{}, comboRes{}, lblHz{}, comboHz{};
    HWND lblScaling{}, comboScaling{};

    HWND grpOutput{}, lblName{}, editName{};
    HWND lblFolder{}, editFolder{}, btnBrowseFolder{};
    HWND lblIcon{}, editIcon{}, btnBrowseIcon{};

    HWND lblNote{};
    HWND btnTest{}, btnCreate{}, btnClose{};

    int importedIconIndex = 0;
    std::wstring importedWorkdir;

    // 5s test countdown state
    ScopedResolution testGuard;
    int testSecondsLeft = 0;

    void create_font() {
        if (hFont) {
            DeleteObject(hFont);
            hFont = nullptr;
        }
        NONCLIENTMETRICSW ncm{};
        ncm.cbSize = sizeof(ncm);
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi)) {
            hFont = CreateFontIndirectW(&ncm.lfMessageFont);
        }
        if (!hFont) {
            hFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        }
    }

    void apply_font_to_children() const {
        EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
            SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
            return TRUE;
        }, reinterpret_cast<LPARAM>(hFont));
    }

    void populate_monitors() {
        displays = enumerate_displays();
        SendMessageW(comboMonitor, CB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < displays.size(); ++i) {
            const auto& d = displays[i];
            std::wstring label = d.friendlyName;
            if (d.isPrimary) {
                label += L" (Primary)";
            }
            label += L" [" + std::to_wstring(d.currentMode.width) + L"x" +
                     std::to_wstring(d.currentMode.height) + L"@" +
                     std::to_wstring(d.currentMode.frequency) + L"Hz]";
            SendMessageW(comboMonitor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (!displays.empty()) {
            SendMessageW(comboMonitor, CB_SETCURSEL, 0, 0);
        }
        populate_resolutions();
    }

    void populate_resolutions() {
        SendMessageW(comboRes, CB_RESETCONTENT, 0, 0);
        currentResolutions.clear();

        const LRESULT monIdx = SendMessageW(comboMonitor, CB_GETCURSEL, 0, 0);
        if (monIdx == CB_ERR || static_cast<size_t>(monIdx) >= displays.size()) {
            populate_hz();
            return;
        }

        const auto& disp = displays[static_cast<size_t>(monIdx)];
        for (const auto& m : disp.modes) {
            ResolutionPair rp{m.width, m.height};
            if (std::find(currentResolutions.begin(), currentResolutions.end(), rp) == currentResolutions.end()) {
                currentResolutions.push_back(rp);
                const std::wstring text = std::to_wstring(m.width) + L" x " + std::to_wstring(m.height);
                SendMessageW(comboRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
            }
        }

        int selIdx = 0;
        for (size_t i = 0; i < currentResolutions.size(); ++i) {
            if (currentResolutions[i].width == disp.currentMode.width &&
                currentResolutions[i].height == disp.currentMode.height) {
                selIdx = static_cast<int>(i);
                break;
            }
        }
        if (!currentResolutions.empty()) {
            SendMessageW(comboRes, CB_SETCURSEL, static_cast<WPARAM>(selIdx), 0);
        }
        populate_hz();
    }

    void populate_hz() {
        SendMessageW(comboHz, CB_RESETCONTENT, 0, 0);
        currentHzOptions.clear();

        const LRESULT monIdx = SendMessageW(comboMonitor, CB_GETCURSEL, 0, 0);
        const LRESULT resIdx = SendMessageW(comboRes, CB_GETCURSEL, 0, 0);
        if (monIdx == CB_ERR || resIdx == CB_ERR ||
            static_cast<size_t>(monIdx) >= displays.size() ||
            static_cast<size_t>(resIdx) >= currentResolutions.size()) {
            return;
        }

        const auto& disp = displays[static_cast<size_t>(monIdx)];
        const auto rp = currentResolutions[static_cast<size_t>(resIdx)];

        std::set<uint32_t, std::greater<uint32_t>> freqs;
        for (const auto& m : disp.modes) {
            if (m.width == rp.width && m.height == rp.height) {
                freqs.insert(m.frequency);
            }
        }

        int selIdx = 0;
        int idx = 0;
        for (uint32_t hz : freqs) {
            currentHzOptions.push_back(hz);
            const std::wstring text = std::to_wstring(hz) + L" Hz";
            SendMessageW(comboHz, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
            if (hz == disp.currentMode.frequency) {
                selIdx = idx;
            }
            ++idx;
        }

        if (!currentHzOptions.empty()) {
            SendMessageW(comboHz, CB_SETCURSEL, static_cast<WPARAM>(selIdx), 0);
        }
    }

    void layout_controls() const {
        const auto S = [this](int px) { return scale_px(px, dpi); };

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int cw = rc.right - rc.left;

        const int margin = S(14);
        const int grpW = cw - 2 * margin;
        const int innerX = margin + S(12);
        const int labelW = S(115);
        const int editX = innerX + labelW + S(8);
        const int btnW = S(86);
        const int gap = S(8);
        const int rowH = S(24);
        const int rowStep = S(30);

        // Group 1: Target Application
        int y = margin;
        const int g1H = S(124);
        MoveWindow(grpTarget, margin, y, grpW, g1H, TRUE);

        int ry = y + S(22);
        const int targetEditW = (margin + grpW - S(12)) - editX - btnW - gap;
        MoveWindow(lblTarget, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(editTarget, editX, ry, targetEditW, rowH, TRUE);
        MoveWindow(btnBrowseTarget, editX + targetEditW + gap, ry, btnW, rowH, TRUE);

        ry += rowStep;
        const int fullEditW = (margin + grpW - S(12)) - editX;
        MoveWindow(lblArgs, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(editArgs, editX, ry, fullEditW, rowH, TRUE);

        ry += rowStep;
        const int timeoutLblW = S(68);
        const int timeoutEditW = S(46);
        const int waitEditW = fullEditW - btnW - timeoutLblW - timeoutEditW - 3 * gap;
        MoveWindow(lblWait, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(editWait, editX, ry, waitEditW, rowH, TRUE);
        int xCursor = editX + waitEditW + gap;
        MoveWindow(btnPickWait, xCursor, ry, btnW, rowH, TRUE);
        xCursor += btnW + gap;
        MoveWindow(lblTimeout, xCursor, ry + S(3), timeoutLblW, S(20), TRUE);
        xCursor += timeoutLblW + gap;
        MoveWindow(editTimeout, xCursor, ry, timeoutEditW, rowH, TRUE);

        // Group 2: Display Settings
        y += g1H + S(10);
        const int g2H = S(124);
        MoveWindow(grpDisplay, margin, y, grpW, g2H, TRUE);

        ry = y + S(22);
        MoveWindow(lblMonitor, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(comboMonitor, editX, ry, fullEditW, S(160), TRUE);

        ry += rowStep;
        const int hzLblW = S(78);
        const int hzComboW = S(96);
        const int resComboW = fullEditW - hzLblW - hzComboW - 2 * gap;
        MoveWindow(lblRes, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(comboRes, editX, ry, resComboW, S(200), TRUE);
        MoveWindow(lblHz, editX + resComboW + gap, ry + S(3), hzLblW, S(20), TRUE);
        MoveWindow(comboHz, editX + resComboW + gap + hzLblW + gap, ry, hzComboW, S(200), TRUE);

        ry += rowStep;
        MoveWindow(lblScaling, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(comboScaling, editX, ry, fullEditW, S(120), TRUE);

        // Group 3: Shortcut Output
        y += g2H + S(10);
        const int g3H = S(124);
        MoveWindow(grpOutput, margin, y, grpW, g3H, TRUE);

        ry = y + S(22);
        MoveWindow(lblName, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(editName, editX, ry, fullEditW, rowH, TRUE);

        ry += rowStep;
        MoveWindow(lblFolder, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(editFolder, editX, ry, targetEditW, rowH, TRUE);
        MoveWindow(btnBrowseFolder, editX + targetEditW + gap, ry, btnW, rowH, TRUE);

        ry += rowStep;
        MoveWindow(lblIcon, innerX, ry + S(3), labelW, S(20), TRUE);
        MoveWindow(editIcon, editX, ry, targetEditW, rowH, TRUE);
        MoveWindow(btnBrowseIcon, editX + targetEditW + gap, ry, btnW, rowH, TRUE);

        // Footer note & action buttons
        y += g3H + S(8);
        MoveWindow(lblNote, margin, y, grpW, S(18), TRUE);

        y += S(24);
        const int testW = S(150);
        const int createW = S(130);
        const int closeW = S(86);
        MoveWindow(btnTest, margin, y, testW, S(28), TRUE);
        MoveWindow(btnClose, cw - margin - closeW, y, closeW, S(28), TRUE);
        MoveWindow(btnCreate, cw - margin - closeW - gap - createW, y, createW, S(28), TRUE);
    }

    bool gather_create_config(CreateConfig& out, std::wstring& errorOut) const {
        out = CreateConfig{};

        const LRESULT monIdx = SendMessageW(comboMonitor, CB_GETCURSEL, 0, 0);
        const LRESULT resIdx = SendMessageW(comboRes, CB_GETCURSEL, 0, 0);
        const LRESULT hzIdx = SendMessageW(comboHz, CB_GETCURSEL, 0, 0);
        const LRESULT scaleIdx = SendMessageW(comboScaling, CB_GETCURSEL, 0, 0);

        if (monIdx == CB_ERR || static_cast<size_t>(monIdx) >= displays.size()) {
            errorOut = L"Please select a monitor.";
            return false;
        }
        if (resIdx == CB_ERR || static_cast<size_t>(resIdx) >= currentResolutions.size()) {
            errorOut = L"Please select a resolution.";
            return false;
        }

        out.launch.display = displays[static_cast<size_t>(monIdx)].deviceName;
        out.launch.width = currentResolutions[static_cast<size_t>(resIdx)].width;
        out.launch.height = currentResolutions[static_cast<size_t>(resIdx)].height;
        if (hzIdx != CB_ERR && static_cast<size_t>(hzIdx) < currentHzOptions.size()) {
            out.launch.hz = currentHzOptions[static_cast<size_t>(hzIdx)];
        }
        if (scaleIdx == 1) {
            out.launch.scaling = ScalingMode::Stretch;
        } else if (scaleIdx == 2) {
            out.launch.scaling = ScalingMode::Center;
        } else {
            out.launch.scaling = ScalingMode::Default;
        }

        out.launch.target = get_window_text(editTarget);
        out.launch.args = get_window_text(editArgs);
        out.launch.workdir = importedWorkdir;
        out.launch.waitProcess = get_window_text(editWait);

        if (out.launch.target.empty()) {
            errorOut = L"Please specify a Target application (.exe) or launcher URI (e.g. steam://rungameid/730).";
            return false;
        }
        if (is_uri_target(out.launch.target)) {
            if (!is_allowed_uri(out.launch.target)) {
                errorOut = L"Unsupported URI scheme in Target. Supported schemes: steam://, com.epicgames.launcher://, battlenet://, uplay://, origin://, ea://, xbox://";
                return false;
            }
            if (out.launch.waitProcess.empty()) {
                errorOut = L"When launching a URI (such as Steam), please fill in 'Wait Process' (for example: cs2.exe) so ChangeResol knows when the game closes.";
                return false;
            }
        }

        const std::wstring timeoutStr = get_window_text(editTimeout);
        try {
            const int t = timeoutStr.empty() ? 60 : std::stoi(timeoutStr);
            if (t < 1 || t > 3600) {
                errorOut = L"Timeout must be between 1 and 3600 seconds.";
                return false;
            }
            out.launch.timeoutSec = static_cast<uint32_t>(t);
        } catch (...) {
            errorOut = L"Invalid timeout value.";
            return false;
        }

        std::wstring shortcutName = sanitize_filename(get_window_text(editName));
        if (shortcutName.empty()) {
            errorOut = L"Please enter a Shortcut Name.";
            return false;
        }

        std::wstring folder = get_window_text(editFolder);
        if (folder.empty()) {
            errorOut = L"Please select a Save Folder.";
            return false;
        }

        std::filesystem::path p(folder);
        p /= shortcutName + L".lnk";
        out.outputPath = p.wstring();

        out.iconPath = get_window_text(editIcon);
        out.iconIndex = importedIconIndex;
        return true;
    }

    void browse_target() {
        wchar_t fileBuf[MAX_PATH * 4]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"Applications & Shortcuts (*.exe;*.url;*.lnk)\0*.exe;*.url;*.lnk\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NODEREFERENCELINKS;
        if (!GetOpenFileNameW(&ofn)) {
            return;
        }

        ImportedTarget imported;
        std::wstring err;
        if (!import_target_file(fileBuf, imported, err)) {
            MessageBoxW(hwnd, err.c_str(), L"ChangeResol - Import Error", MB_ICONERROR | MB_OK);
            return;
        }

        SetWindowTextW(editTarget, imported.target.c_str());
        SetWindowTextW(editArgs, imported.args.c_str());
        importedWorkdir = imported.workdir;
        if (!imported.suggestedWaitProcess.empty()) {
            SetWindowTextW(editWait, imported.suggestedWaitProcess.c_str());
        } else if (!is_uri_target(imported.target)) {
            SetWindowTextW(editWait, L"");
        }
        if (!imported.displayName.empty()) {
            SetWindowTextW(editName, imported.displayName.c_str());
        }
        if (!imported.iconPath.empty()) {
            SetWindowTextW(editIcon, imported.iconPath.c_str());
            importedIconIndex = imported.iconIndex;
        }
    }

    void browse_wait_process() {
        wchar_t fileBuf[MAX_PATH * 4]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameW(&ofn)) {
            return;
        }
        const std::wstring exeOnly = std::filesystem::path(fileBuf).filename().wstring();
        SetWindowTextW(editWait, exeOnly.c_str());
    }

    void browse_folder() {
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg)))) {
            return;
        }
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        }
        if (SUCCEEDED(dlg->Show(hwnd))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    SetWindowTextW(editFolder, path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }

    void browse_icon() {
        wchar_t fileBuf[MAX_PATH * 4]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"Icons & Executables (*.exe;*.ico;*.dll)\0*.exe;*.ico;*.dll\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            SetWindowTextW(editIcon, fileBuf);
            importedIconIndex = 0;
        }
    }

    void stop_resolution_test() {
        if (testSecondsLeft > 0 || testGuard.is_changed()) {
            KillTimer(hwnd, kTestTimerId);
            testGuard.restore();
            testSecondsLeft = 0;
            SetWindowTextW(btnTest, L"Test Resolution (5s)");
        }
    }

    void start_resolution_test() {
        if (testSecondsLeft > 0) {
            stop_resolution_test();
            return;
        }

        const LRESULT monIdx = SendMessageW(comboMonitor, CB_GETCURSEL, 0, 0);
        const LRESULT resIdx = SendMessageW(comboRes, CB_GETCURSEL, 0, 0);
        const LRESULT hzIdx = SendMessageW(comboHz, CB_GETCURSEL, 0, 0);
        const LRESULT scaleIdx = SendMessageW(comboScaling, CB_GETCURSEL, 0, 0);
        if (monIdx == CB_ERR || resIdx == CB_ERR) {
            return;
        }

        const std::wstring dev = displays[static_cast<size_t>(monIdx)].deviceName;
        const auto rp = currentResolutions[static_cast<size_t>(resIdx)];
        const uint32_t hz = (hzIdx != CB_ERR && static_cast<size_t>(hzIdx) < currentHzOptions.size())
                                ? currentHzOptions[static_cast<size_t>(hzIdx)]
                                : 0;
        ScalingMode scaling = ScalingMode::Default;
        if (scaleIdx == 1) scaling = ScalingMode::Stretch;
        else if (scaleIdx == 2) scaling = ScalingMode::Center;

        std::wstring err;
        if (!testGuard.apply(dev, rp.width, rp.height, hz, scaling, err)) {
            MessageBoxW(hwnd, err.c_str(), L"ChangeResol - Test Failed", MB_ICONERROR | MB_OK);
            return;
        }

        if (!testGuard.is_changed()) {
            MessageBoxW(hwnd, L"Monitor is already at the selected resolution and refresh rate.",
                        L"ChangeResol", MB_ICONINFORMATION | MB_OK);
            return;
        }

        testSecondsLeft = 5;
        SetWindowTextW(btnTest, L"Revert Now (5s)");
        SetTimer(hwnd, kTestTimerId, 1000, nullptr);
    }

    void on_create_shortcut() {
        stop_resolution_test();
        CreateConfig cfg;
        std::wstring err;
        if (!gather_create_config(cfg, err)) {
            MessageBoxW(hwnd, err.c_str(), L"ChangeResol - Validation", MB_ICONWARNING | MB_OK);
            return;
        }

        const std::wstring selfPath = get_self_exe_path();
        if (!create_shortcut(cfg, selfPath, err)) {
            MessageBoxW(hwnd, err.c_str(), L"ChangeResol - Error", MB_ICONERROR | MB_OK);
            return;
        }

        const std::wstring msg = L"Shortcut created successfully:\n\n" + cfg.outputPath +
                                 L"\n\nTarget resolution: " + std::to_wstring(cfg.launch.width) +
                                 L"x" + std::to_wstring(cfg.launch.height) +
                                 (cfg.launch.hz > 0 ? (L" @ " + std::to_wstring(cfg.launch.hz) + L" Hz") : L"");
        MessageBoxW(hwnd, msg.c_str(), L"ChangeResol - Done", MB_ICONINFORMATION | MB_OK);
    }
};

LRESULT CALLBACK gui_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<GuiState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<GuiState*>(cs->lpCreateParams);
        state->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));

        state->dpi = GetDpiForWindow(hwnd);
        state->create_font();

        auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id = 0) -> HWND {
            return CreateWindowExW(
                0, cls, text, WS_CHILD | WS_VISIBLE | style,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                state->hInstance, nullptr);
        };
        auto mkEdit = [&](const wchar_t* text, int id, DWORD extra = 0) -> HWND {
            return CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", text,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                state->hInstance, nullptr);
        };

        // Group 1: Target Application
        state->grpTarget = mk(L"BUTTON", L"Target Application", BS_GROUPBOX, IDC_GRP_TARGET);
        state->lblTarget = mk(L"STATIC", L"Target (.exe / URI):", SS_LEFT);
        state->editTarget = mkEdit(L"", IDC_EDIT_TARGET);
        state->btnBrowseTarget = mk(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, IDC_BTN_BROWSE_TARGET);
        SendMessageW(state->editTarget, EM_SETCUEBANNER, FALSE,
                     reinterpret_cast<LPARAM>(L"Path to .exe, .url (Steam), or steam://rungameid/730"));

        state->lblArgs = mk(L"STATIC", L"Arguments (opt.):", SS_LEFT);
        state->editArgs = mkEdit(L"", IDC_EDIT_ARGS);
        SendMessageW(state->editArgs, EM_SETCUEBANNER, FALSE,
                     reinterpret_cast<LPARAM>(L"Optional launch flags (e.g. -novid -high)"));

        state->lblWait = mk(L"STATIC", L"Wait Process:", SS_LEFT);
        state->editWait = mkEdit(L"", IDC_EDIT_WAITPROC);
        SendMessageW(state->editWait, EM_SETCUEBANNER, FALSE,
                     reinterpret_cast<LPARAM>(L"For Steam/launchers, e.g. cs2.exe"));
        state->btnPickWait = mk(L"BUTTON", L"Pick .exe...", WS_TABSTOP | BS_PUSHBUTTON, IDC_BTN_PICK_WAITPROC);
        state->lblTimeout = mk(L"STATIC", L"Timeout (s):", SS_RIGHT);
        state->editTimeout = mkEdit(L"60", IDC_EDIT_TIMEOUT, ES_NUMBER);

        // Group 2: Display Settings
        state->grpDisplay = mk(L"BUTTON", L"Display Settings", BS_GROUPBOX, IDC_GRP_DISPLAY);
        state->lblMonitor = mk(L"STATIC", L"Monitor:", SS_LEFT);
        state->comboMonitor = mk(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, IDC_COMBO_MONITOR);
        state->lblRes = mk(L"STATIC", L"Resolution:", SS_LEFT);
        state->comboRes = mk(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, IDC_COMBO_RES);
        state->lblHz = mk(L"STATIC", L"Refresh Rate:", SS_RIGHT);
        state->comboHz = mk(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, IDC_COMBO_HZ);
        state->lblScaling = mk(L"STATIC", L"Scaling Mode:", SS_LEFT);
        state->comboScaling = mk(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, IDC_COMBO_SCALING);

        SendMessageW(state->comboScaling, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Default (Driver)"));
        SendMessageW(state->comboScaling, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Stretch (Full Panel)"));
        SendMessageW(state->comboScaling, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Center (Black Bars / 1:1)"));
        SendMessageW(state->comboScaling, CB_SETCURSEL, 0, 0);

        // Group 3: Shortcut Output
        state->grpOutput = mk(L"BUTTON", L"Shortcut Output", BS_GROUPBOX, IDC_GRP_OUTPUT);
        state->lblName = mk(L"STATIC", L"Shortcut Name:", SS_LEFT);
        state->editName = mkEdit(L"", IDC_EDIT_NAME);
        SendMessageW(state->editName, EM_SETCUEBANNER, FALSE,
                     reinterpret_cast<LPARAM>(L"e.g. Counter-Strike 2 (1280x960)"));
        state->lblFolder = mk(L"STATIC", L"Save Folder:", SS_LEFT);
        state->editFolder = mkEdit(get_desktop_folder().c_str(), IDC_EDIT_FOLDER);
        state->btnBrowseFolder = mk(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, IDC_BTN_BROWSE_FOLDER);
        state->lblIcon = mk(L"STATIC", L"Shortcut Icon:", SS_LEFT);
        state->editIcon = mkEdit(L"", IDC_EDIT_ICON);
        state->btnBrowseIcon = mk(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, IDC_BTN_BROWSE_ICON);

        state->lblNote = mk(
            L"STATIC",
            L"Tip: Keep changeresol.exe in its current folder so created shortcuts continue to work.",
            SS_LEFT);
        state->btnTest = mk(L"BUTTON", L"Test Resolution (5s)", WS_TABSTOP | BS_PUSHBUTTON, IDC_BTN_TEST_RES);
        state->btnCreate = mk(L"BUTTON", L"Create Shortcut", WS_TABSTOP | BS_DEFPUSHBUTTON, IDC_BTN_CREATE);
        state->btnClose = mk(L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, IDC_BTN_CLOSE);

        state->apply_font_to_children();
        state->populate_monitors();
        state->layout_controls();
        return 0;
    }

    case WM_DPICHANGED: {
        if (state) {
            state->dpi = HIWORD(wParam);
            state->create_font();
            state->apply_font_to_children();
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            state->layout_controls();
        }
        return 0;
    }

    case WM_TIMER: {
        if (state && wParam == kTestTimerId) {
            --state->testSecondsLeft;
            if (state->testSecondsLeft <= 0) {
                state->stop_resolution_test();
            } else {
                const std::wstring txt = L"Revert Now (" + std::to_wstring(state->testSecondsLeft) + L"s)";
                SetWindowTextW(state->btnTest, txt.c_str());
            }
        }
        return 0;
    }

    case WM_COMMAND: {
        if (!state) break;
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);

        if (code == CBN_SELCHANGE) {
            if (id == IDC_COMBO_MONITOR) {
                state->populate_resolutions();
            } else if (id == IDC_COMBO_RES) {
                state->populate_hz();
            }
            return 0;
        }

        if (code == BN_CLICKED) {
            switch (id) {
            case IDC_BTN_BROWSE_TARGET:
                state->browse_target();
                return 0;
            case IDC_BTN_PICK_WAITPROC:
                state->browse_wait_process();
                return 0;
            case IDC_BTN_BROWSE_FOLDER:
                state->browse_folder();
                return 0;
            case IDC_BTN_BROWSE_ICON:
                state->browse_icon();
                return 0;
            case IDC_BTN_TEST_RES:
                state->start_resolution_test();
                return 0;
            case IDC_BTN_CREATE:
                state->on_create_shortcut();
                return 0;
            case IDC_BTN_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            default:
                break;
            }
        }
        break;
    }

    case WM_CLOSE:
        if (state) {
            state->stop_resolution_test();
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (state) {
            state->stop_resolution_test();
            if (state->hFont) {
                DeleteObject(state->hFont);
                state->hFont = nullptr;
            }
        }
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int run_gui(HINSTANCE hInstance, int nCmdShow) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needUninit = (coHr == S_OK || coHr == S_FALSE);

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    GuiState state;
    state.hInstance = hInstance;

    const wchar_t* kClassName = L"ChangeResolMainWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = gui_wnd_proc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    const UINT sysDpi = GetDpiForSystem();
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_CONTROLPARENT;

    RECT wr{0, 0, scale_px(kBaseWidth, sysDpi), scale_px(kBaseHeight, sysDpi)};
    AdjustWindowRectExForDpi(&wr, style, FALSE, exStyle, sysDpi);
    const int winW = wr.right - wr.left;
    const int winH = wr.bottom - wr.top;

    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int posX = workArea.left + ((workArea.right - workArea.left) - winW) / 2;
    const int posY = workArea.top + ((workArea.bottom - workArea.top) - winH) / 2;

    HWND hwnd = CreateWindowExW(
        exStyle, kClassName, L"ChangeResol - Resolution Shortcut Creator",
        style, posX, posY, winW, winH,
        nullptr, nullptr, hInstance, &state);
    if (!hwnd) {
        if (needUninit) CoUninitialize();
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (needUninit) {
        CoUninitialize();
    }
    return static_cast<int>(msg.wParam);
}

} // namespace changeresol
