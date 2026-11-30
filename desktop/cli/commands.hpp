#pragma once

#include "services/desktop_settings.hpp"

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>

namespace nespole::cli {

void usage(std::ostream& out);

bool is_headless_command(std::span<const std::filesystem::path> args);

int run_headless(std::span<const std::filesystem::path> args);

std::optional<nespole::desktop::DesktopLaunchRequest> parse_desktop_args(
    std::span<const std::filesystem::path> args, std::ostream& err);

}
