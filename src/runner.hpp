#pragma once

#include "cli.hpp"

#include <string>

namespace changeresol {

/// Applies the configured display mode, launches the target application,
/// waits for exit at 0% CPU, and guarantees restoration of the original resolution.
int run_session(const LaunchConfig& cfg, std::wstring& errorOut);

} // namespace changeresol
