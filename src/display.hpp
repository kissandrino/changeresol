#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace changeresol {

enum class ScalingMode {
    Default,
    Stretch,
    Center,
};

struct DisplayMode {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t frequency = 0;

    bool operator==(const DisplayMode& other) const noexcept = default;
};

struct DisplayInfo {
    std::wstring deviceName;
    std::wstring friendlyName;
    bool isPrimary = false;
    DisplayMode currentMode;
    std::vector<DisplayMode> modes;
};

/// Enumerates attached desktop displays and their supported display modes.
std::vector<DisplayInfo> enumerate_displays();

/// Selects the best matching DisplayMode for the requested dimensions and optional Hz.
/// When reqHz == 0, prefers currentMode.frequency if supported, otherwise highest available Hz.
std::optional<DisplayMode> select_best_mode(
    const std::vector<DisplayMode>& modes,
    const DisplayMode& currentMode,
    uint32_t reqWidth,
    uint32_t reqHeight,
    uint32_t reqHz);

/// Resolves an optional display device name; empty resolves to the primary display device name.
std::wstring resolve_device_name(const std::wstring& requestedDevice);

/// Formats a human-readable DISP_CHANGE_* error message.
std::wstring format_disp_change_error(LONG code);

/// RAII guard that applies a temporary CDS_FULLSCREEN display mode and restores the original on scope exit.
class ScopedResolution {
public:
    ScopedResolution() = default;
    ~ScopedResolution() noexcept;

    ScopedResolution(const ScopedResolution&) = delete;
    ScopedResolution& operator=(const ScopedResolution&) = delete;

    ScopedResolution(ScopedResolution&& other) noexcept;
    ScopedResolution& operator=(ScopedResolution&& other) noexcept;

    /// Applies the requested display mode temporarily. Returns false with errorOut on failure.
    bool apply(
        const std::wstring& deviceName,
        uint32_t width,
        uint32_t height,
        uint32_t hz,
        ScalingMode scaling,
        std::wstring& errorOut);

    /// Restores the original display settings. Safe to call multiple times.
    void restore() noexcept;

    bool is_changed() const noexcept { return changed_; }

private:
    std::wstring deviceName_;
    DEVMODEW originalDm_{};
    bool changed_ = false;
};

} // namespace changeresol
