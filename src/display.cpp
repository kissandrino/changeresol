#include "display.hpp"

#include <algorithm>
#include <tuple>

namespace changeresol {

namespace {

bool collect_modes_for_device(const wchar_t* deviceName, DWORD requiredBpp, std::vector<DisplayMode>& outModes) {
    outModes.clear();
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);

    for (DWORD modeIdx = 0; EnumDisplaySettingsExW(deviceName, modeIdx, &dm, 0); ++modeIdx) {
        if (requiredBpp != 0 && dm.dmBitsPerPel != requiredBpp) {
            continue;
        }
        if (dm.dmPelsWidth == 0 || dm.dmPelsHeight == 0) {
            continue;
        }
        outModes.push_back(DisplayMode{dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency});
    }

    std::sort(outModes.begin(), outModes.end(), [](const DisplayMode& a, const DisplayMode& b) {
        return std::tie(a.width, a.height, a.frequency) > std::tie(b.width, b.height, b.frequency);
    });
    outModes.erase(std::unique(outModes.begin(), outModes.end()), outModes.end());
    return !outModes.empty();
}

const wchar_t* device_ptr(const std::wstring& deviceName) noexcept {
    return deviceName.empty() ? nullptr : deviceName.c_str();
}

} // namespace

std::vector<DisplayInfo> enumerate_displays() {
    std::vector<DisplayInfo> displays;

    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        if ((dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) == 0) {
            continue;
        }

        DisplayInfo info;
        info.deviceName = dd.DeviceName;
        info.isPrimary = (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;

        DISPLAY_DEVICEW mon{};
        mon.cb = sizeof(mon);
        if (EnumDisplayDevicesW(dd.DeviceName, 0, &mon, 0) && mon.DeviceString[0] != L'\0') {
            info.friendlyName = mon.DeviceString;
        } else {
            info.friendlyName = dd.DeviceString;
        }

        DEVMODEW cur{};
        cur.dmSize = sizeof(cur);
        if (EnumDisplaySettingsExW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &cur, 0)) {
            info.currentMode = DisplayMode{cur.dmPelsWidth, cur.dmPelsHeight, cur.dmDisplayFrequency};
        }

        if (!collect_modes_for_device(dd.DeviceName, 32, info.modes)) {
            collect_modes_for_device(dd.DeviceName, 0, info.modes);
        }

        displays.push_back(std::move(info));
    }

    // Keep primary display first for predictable UX.
    std::stable_sort(displays.begin(), displays.end(), [](const DisplayInfo& a, const DisplayInfo& b) {
        return a.isPrimary && !b.isPrimary;
    });

    return displays;
}

std::optional<DisplayMode> select_best_mode(
    const std::vector<DisplayMode>& modes,
    const DisplayMode& currentMode,
    uint32_t reqWidth,
    uint32_t reqHeight,
    uint32_t reqHz) {
    if (reqWidth == 0 || reqHeight == 0) {
        return std::nullopt;
    }

    if (reqHz > 0) {
        for (const auto& m : modes) {
            if (m.width == reqWidth && m.height == reqHeight && m.frequency == reqHz) {
                return m;
            }
        }
        return std::nullopt;
    }

    std::optional<DisplayMode> best;
    for (const auto& m : modes) {
        if (m.width != reqWidth || m.height != reqHeight) {
            continue;
        }
        if (currentMode.frequency > 0 && m.frequency == currentMode.frequency) {
            return m;
        }
        if (!best.has_value() || m.frequency > best->frequency) {
            best = m;
        }
    }
    return best;
}

std::wstring resolve_device_name(const std::wstring& requestedDevice) {
    if (!requestedDevice.empty()) {
        return requestedDevice;
    }
    const auto displays = enumerate_displays();
    for (const auto& d : displays) {
        if (d.isPrimary) {
            return d.deviceName;
        }
    }
    return displays.empty() ? std::wstring{} : displays.front().deviceName;
}

std::wstring format_disp_change_error(LONG code) {
    switch (code) {
    case DISP_CHANGE_SUCCESSFUL:
        return L"Success";
    case DISP_CHANGE_RESTART:
        return L"A system restart is required for the display mode change";
    case DISP_CHANGE_FAILED:
        return L"The display driver failed the specified graphics mode";
    case DISP_CHANGE_BADMODE:
        return L"The graphics mode is not supported by this display";
    case DISP_CHANGE_NOTUPDATED:
        return L"Unable to write settings to the registry";
    case DISP_CHANGE_BADFLAGS:
        return L"An invalid set of display flags was passed";
    case DISP_CHANGE_BADPARAM:
        return L"An invalid display parameter was passed";
    case DISP_CHANGE_BADDUALVIEW:
        return L"The settings change was unsuccessful because the system is DualView capable";
    default:
        return L"ChangeDisplaySettingsExW failed with code " + std::to_wstring(code);
    }
}

ScopedResolution::~ScopedResolution() noexcept {
    restore();
}

ScopedResolution::ScopedResolution(ScopedResolution&& other) noexcept
    : deviceName_(std::move(other.deviceName_))
    , originalDm_(other.originalDm_)
    , changed_(other.changed_) {
    other.changed_ = false;
}

ScopedResolution& ScopedResolution::operator=(ScopedResolution&& other) noexcept {
    if (this != &other) {
        restore();
        deviceName_ = std::move(other.deviceName_);
        originalDm_ = other.originalDm_;
        changed_ = other.changed_;
        other.changed_ = false;
    }
    return *this;
}

bool ScopedResolution::apply(
    const std::wstring& deviceName,
    uint32_t width,
    uint32_t height,
    uint32_t hz,
    ScalingMode scaling,
    std::wstring& errorOut) {
    restore();

    deviceName_ = resolve_device_name(deviceName);
    const wchar_t* dev = device_ptr(deviceName_);

    ZeroMemory(&originalDm_, sizeof(originalDm_));
    originalDm_.dmSize = sizeof(originalDm_);
    if (!EnumDisplaySettingsExW(dev, ENUM_CURRENT_SETTINGS, &originalDm_, 0)) {
        errorOut = L"Failed to query current display settings for the target monitor.";
        return false;
    }

    uint32_t targetHz = hz;
    if (targetHz == 0) {
        std::vector<DisplayMode> modes;
        if (!collect_modes_for_device(dev, originalDm_.dmBitsPerPel, modes)) {
            collect_modes_for_device(dev, 0, modes);
        }
        const DisplayMode current{originalDm_.dmPelsWidth, originalDm_.dmPelsHeight, originalDm_.dmDisplayFrequency};
        if (const auto best = select_best_mode(modes, current, width, height, 0)) {
            targetHz = best->frequency;
        } else {
            targetHz = originalDm_.dmDisplayFrequency;
        }
    }

    if (originalDm_.dmPelsWidth == width &&
        originalDm_.dmPelsHeight == height &&
        (targetHz == 0 || originalDm_.dmDisplayFrequency == targetHz) &&
        scaling == ScalingMode::Default) {
        changed_ = false;
        return true;
    }

    DEVMODEW target = originalDm_;
    target.dmPelsWidth = width;
    target.dmPelsHeight = height;
    target.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    if (targetHz > 0) {
        target.dmDisplayFrequency = targetHz;
        target.dmFields |= DM_DISPLAYFREQUENCY;
    }

    if (scaling == ScalingMode::Stretch) {
        target.dmDisplayFixedOutput = DMDFO_STRETCH;
        target.dmFields |= DM_DISPLAYFIXEDOUTPUT;
    } else if (scaling == ScalingMode::Center) {
        target.dmDisplayFixedOutput = DMDFO_CENTER;
        target.dmFields |= DM_DISPLAYFIXEDOUTPUT;
    }

    LONG testRes = ChangeDisplaySettingsExW(dev, &target, nullptr, CDS_TEST, nullptr);
    if (testRes != DISP_CHANGE_SUCCESSFUL && (target.dmFields & DM_DISPLAYFIXEDOUTPUT) != 0) {
        // Some GPU drivers reject DM_DISPLAYFIXEDOUTPUT flags even when the resolution itself is valid.
        target.dmFields &= ~DM_DISPLAYFIXEDOUTPUT;
        target.dmDisplayFixedOutput = DMDFO_DEFAULT;
        testRes = ChangeDisplaySettingsExW(dev, &target, nullptr, CDS_TEST, nullptr);
    }

    if (testRes != DISP_CHANGE_SUCCESSFUL) {
        errorOut = L"Unsupported display mode (" + std::to_wstring(width) + L"x" + std::to_wstring(height) +
                   L"@" + std::to_wstring(targetHz) + L"Hz): " + format_disp_change_error(testRes);
        return false;
    }

    const LONG applyRes = ChangeDisplaySettingsExW(dev, &target, nullptr, CDS_FULLSCREEN, nullptr);
    if (applyRes != DISP_CHANGE_SUCCESSFUL) {
        errorOut = L"Failed to apply display mode: " + format_disp_change_error(applyRes);
        return false;
    }

    changed_ = true;
    return true;
}

void ScopedResolution::restore() noexcept {
    if (!changed_) {
        return;
    }
    changed_ = false;

    const wchar_t* dev = device_ptr(deviceName_);
    ChangeDisplaySettingsExW(dev, nullptr, nullptr, 0, nullptr);

    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (EnumDisplaySettingsExW(dev, ENUM_CURRENT_SETTINGS, &current, 0)) {
        if (current.dmPelsWidth != originalDm_.dmPelsWidth ||
            current.dmPelsHeight != originalDm_.dmPelsHeight ||
            current.dmDisplayFrequency != originalDm_.dmDisplayFrequency) {
            originalDm_.dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
            ChangeDisplaySettingsExW(dev, &originalDm_, nullptr, 0, nullptr);
        }
    }
}

} // namespace changeresol
