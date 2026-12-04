#include "shortcut.hpp"

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <array>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace changeresol {

namespace {

class ScopedCom {
public:
    explicit ScopedCom(DWORD coinit) noexcept {
        hr_ = CoInitializeEx(nullptr, coinit);
        shouldUninit_ = (hr_ == S_OK || hr_ == S_FALSE);
    }
    ~ScopedCom() noexcept {
        if (shouldUninit_) {
            CoUninitialize();
        }
    }
    ScopedCom(const ScopedCom&) = delete;
    ScopedCom& operator=(const ScopedCom&) = delete;

    HRESULT hr() const noexcept { return hr_; }

private:
    HRESULT hr_ = E_FAIL;
    bool shouldUninit_ = false;
};

template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ~ComPtr() noexcept { reset(); }
    void reset() noexcept {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** put() noexcept {
        reset();
        return &ptr;
    }
    T* operator->() const noexcept { return ptr; }
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

std::wstring trim_ws(std::wstring_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == L' ' || sv[start] == L'\t' || sv[start] == L'\r' || sv[start] == L'\n')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == L' ' || sv[end - 1] == L'\t' || sv[end - 1] == L'\r' || sv[end - 1] == L'\n')) {
        --end;
    }
    return std::wstring(sv.substr(start, end - start));
}

bool iequals(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

bool istarts_with(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

std::wstring suggest_wait_process_for_uri(std::wstring_view uri) {
    static constexpr std::wstring_view kSteamPrefix = L"steam://rungameid/";
    static constexpr std::wstring_view kSteamLaunchPrefix = L"steam://launch/";

    std::wstring_view rest;
    if (istarts_with(uri, kSteamPrefix)) {
        rest = uri.substr(kSteamPrefix.size());
    } else if (istarts_with(uri, kSteamLaunchPrefix)) {
        rest = uri.substr(kSteamLaunchPrefix.size());
    } else {
        return {};
    }

    size_t len = 0;
    while (len < rest.size() && rest[len] >= L'0' && rest[len] <= L'9') {
        ++len;
    }
    const std::wstring_view appId = rest.substr(0, len);

    struct SteamMapping {
        std::wstring_view appId;
        std::wstring_view exe;
    };
    static constexpr std::array<SteamMapping, 10> kKnownGames = {{
        {L"730", L"cs2.exe"},
        {L"570", L"dota2.exe"},
        {L"440", L"hl2.exe"},
        {L"1172470", L"r5apex.exe"},
        {L"578080", L"TslGame.exe"},
        {L"252490", L"RustClient.exe"},
        {L"271590", L"GTA5.exe"},
        {L"1085660", L"destiny2.exe"},
        {L"230410", L"Warframe.x64.exe"},
        {L"359550", L"RainbowSix.exe"},
    }};

    for (const auto& entry : kKnownGames) {
        if (appId == entry.appId) {
            return std::wstring(entry.exe);
        }
    }
    return {};
}

bool read_text_file_auto_encoding(const std::wstring& path, std::wstring& out) {
    std::ifstream file(std::filesystem::path(path), std::ios::binary);
    if (!file) {
        return false;
    }
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (bytes.empty()) {
        out.clear();
        return true;
    }

    // UTF-16 LE BOM
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        const size_t wcharCount = (bytes.size() - 2) / 2;
        out.resize(wcharCount);
        memcpy(out.data(), bytes.data() + 2, wcharCount * sizeof(wchar_t));
        return true;
    }

    // UTF-8 BOM
    size_t offset = 0;
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        offset = 3;
    }

    const int srcLen = static_cast<int>(bytes.size() - offset);
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data() + offset, srcLen, nullptr, 0);
    UINT cp = CP_UTF8;
    if (wlen <= 0) {
        cp = CP_ACP;
        wlen = MultiByteToWideChar(cp, 0, bytes.data() + offset, srcLen, nullptr, 0);
    }
    if (wlen <= 0) {
        return false;
    }
    out.resize(static_cast<size_t>(wlen));
    MultiByteToWideChar(cp, 0, bytes.data() + offset, srcLen, out.data(), wlen);
    return true;
}

} // namespace

std::wstring get_self_exe_path() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

bool parse_internet_shortcut_content(
    const std::wstring& content,
    const std::wstring& fileStem,
    ImportedTarget& out) {
    out = ImportedTarget{};
    out.displayName = fileStem;

    bool inInternetShortcut = false;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find(L'\n', pos);
        if (nl == std::wstring::npos) {
            nl = content.size();
        }
        const std::wstring line = trim_ws(std::wstring_view(content).substr(pos, nl - pos));
        pos = (nl < content.size()) ? nl + 1 : nl;

        if (line.empty() || line[0] == L';' || line[0] == L'#') {
            continue;
        }
        if (line.front() == L'[' && line.back() == L']') {
            inInternetShortcut = iequals(line, L"[InternetShortcut]");
            continue;
        }
        if (!inInternetShortcut) {
            continue;
        }

        const size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }
        const std::wstring key = trim_ws(std::wstring_view(line).substr(0, eq));
        const std::wstring val = trim_ws(std::wstring_view(line).substr(eq + 1));

        if (iequals(key, L"URL")) {
            out.target = val;
        } else if (iequals(key, L"IconFile")) {
            out.iconPath = val;
        } else if (iequals(key, L"IconIndex")) {
            try {
                out.iconIndex = std::stoi(val);
            } catch (...) {
                out.iconIndex = 0;
            }
        }
    }

    if (out.target.empty()) {
        return false;
    }

    out.suggestedWaitProcess = suggest_wait_process_for_uri(out.target);
    return true;
}

bool import_target_file(const std::wstring& filePath, ImportedTarget& out, std::wstring& errorOut) {
    out = ImportedTarget{};
    std::error_code ec;
    const std::filesystem::path p(filePath);
    if (!std::filesystem::exists(p, ec)) {
        errorOut = L"Selected file does not exist: " + filePath;
        return false;
    }

    const std::wstring ext = p.extension().wstring();
    const std::wstring stem = p.stem().wstring();

    if (iequals(ext, L".url")) {
        std::wstring content;
        if (!read_text_file_auto_encoding(filePath, content)) {
            errorOut = L"Failed to read .url shortcut file.";
            return false;
        }
        if (!parse_internet_shortcut_content(content, stem, out)) {
            errorOut = L"The .url file does not contain a valid [InternetShortcut] URL.";
            return false;
        }
        if (is_uri_target(out.target) && !is_allowed_uri(out.target)) {
            errorOut = L"Unsupported URI scheme in .url shortcut: " + out.target;
            return false;
        }
        return true;
    }

    if (iequals(ext, L".lnk")) {
        ScopedCom com(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(com.hr()) && com.hr() != RPC_E_CHANGED_MODE) {
            errorOut = L"Failed to initialize COM to read .lnk shortcut.";
            return false;
        }

        ComPtr<IShellLinkW> shellLink;
        HRESULT hr = CoCreateInstance(
            CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
            reinterpret_cast<void**>(shellLink.put()));
        if (FAILED(hr)) {
            errorOut = L"Failed to create IShellLinkW instance.";
            return false;
        }

        ComPtr<IPersistFile> persistFile;
        hr = shellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(persistFile.put()));
        if (FAILED(hr)) {
            errorOut = L"Failed to query IPersistFile.";
            return false;
        }

        hr = persistFile->Load(filePath.c_str(), STGM_READ);
        if (FAILED(hr)) {
            errorOut = L"Failed to load .lnk file.";
            return false;
        }

        wchar_t buf[MAX_PATH * 4]{};
        if (SUCCEEDED(shellLink->GetPath(buf, static_cast<int>(std::size(buf)), nullptr, SLGP_RAWPATH))) {
            out.target = buf;
        }
        buf[0] = L'\0';
        if (SUCCEEDED(shellLink->GetArguments(buf, static_cast<int>(std::size(buf))))) {
            out.args = buf;
        }
        buf[0] = L'\0';
        if (SUCCEEDED(shellLink->GetWorkingDirectory(buf, static_cast<int>(std::size(buf))))) {
            out.workdir = buf;
        }
        buf[0] = L'\0';
        int iconIdx = 0;
        if (SUCCEEDED(shellLink->GetIconLocation(buf, static_cast<int>(std::size(buf)), &iconIdx))) {
            out.iconPath = buf;
            out.iconIndex = iconIdx;
        }
        if (out.iconPath.empty() && !out.target.empty()) {
            out.iconPath = out.target;
        }
        out.displayName = stem;
        if (out.target.empty()) {
            errorOut = L"Shortcut has no file path target (it may be a virtual shell item).";
            return false;
        }
        return true;
    }

    // Default: treat as direct executable.
    out.target = filePath;
    out.workdir = p.parent_path().wstring();
    out.iconPath = filePath;
    out.iconIndex = 0;
    out.displayName = stem;
    return true;
}

bool create_shortcut(const CreateConfig& cfg, const std::wstring& selfExePath, std::wstring& errorOut) {
    if (selfExePath.empty()) {
        errorOut = L"Could not resolve changeresol.exe path.";
        return false;
    }
    if (cfg.outputPath.empty()) {
        errorOut = L"Shortcut output path cannot be empty.";
        return false;
    }
    if (cfg.launch.width == 0 || cfg.launch.height == 0 || cfg.launch.target.empty()) {
        errorOut = L"Width, height, and target are required to create a shortcut.";
        return false;
    }
    if (is_uri_target(cfg.launch.target) && !is_allowed_uri(cfg.launch.target)) {
        errorOut = L"Unsupported URI scheme: " + cfg.launch.target;
        return false;
    }

    std::filesystem::path outPath(cfg.outputPath);
    if (!iequals(outPath.extension().wstring(), L".lnk")) {
        outPath += L".lnk";
    }

    std::error_code ec;
    if (outPath.has_parent_path()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
    }

    ScopedCom com(COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com.hr()) && com.hr() != RPC_E_CHANGED_MODE) {
        errorOut = L"Failed to initialize COM.";
        return false;
    }

    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
        reinterpret_cast<void**>(shellLink.put()));
    if (FAILED(hr)) {
        errorOut = L"CoCreateInstance(CLSID_ShellLink) failed.";
        return false;
    }

    const std::wstring runArgs = build_run_arguments(cfg.launch);
    shellLink->SetPath(selfExePath.c_str());
    shellLink->SetArguments(runArgs.c_str());

    std::wstring workDir = cfg.launch.workdir;
    if (workDir.empty() && !is_uri_target(cfg.launch.target)) {
        workDir = std::filesystem::path(cfg.launch.target).parent_path().wstring();
    }
    if (workDir.empty()) {
        workDir = std::filesystem::path(selfExePath).parent_path().wstring();
    }
    shellLink->SetWorkingDirectory(workDir.c_str());

    if (!cfg.description.empty()) {
        shellLink->SetDescription(cfg.description.c_str());
    } else {
        const std::wstring desc = L"Launch at " + std::to_wstring(cfg.launch.width) + L"x" +
                                  std::to_wstring(cfg.launch.height);
        shellLink->SetDescription(desc.c_str());
    }

    std::wstring iconPath = cfg.iconPath;
    int iconIndex = cfg.iconIndex;
    if (iconPath.empty()) {
        if (!is_uri_target(cfg.launch.target)) {
            iconPath = cfg.launch.target;
        } else {
            iconPath = selfExePath;
        }
        iconIndex = 0;
    }
    shellLink->SetIconLocation(iconPath.c_str(), iconIndex);

    ComPtr<IPersistFile> persistFile;
    hr = shellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(persistFile.put()));
    if (FAILED(hr)) {
        errorOut = L"Failed to query IPersistFile on shell link.";
        return false;
    }

    hr = persistFile->Save(outPath.wstring().c_str(), TRUE);
    if (FAILED(hr)) {
        errorOut = L"Failed to save shortcut to: " + outPath.wstring();
        return false;
    }

    return true;
}

} // namespace changeresol
