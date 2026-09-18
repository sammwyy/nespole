#pragma once

#include "services/desktop_settings.hpp"

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>

namespace nespole::cli {

void usage(std::ostream& out);

// Returns true if the argument list invokes a headless CLI subcommand (run, accuracycoin, inspect, extract, disasm, cheats)
bool is_headless_command(std::span<const std::filesystem::path> args);

// Executes a headless CLI subcommand
int run_headless(std::span<const std::filesystem::path> args);

// Parses desktop GUI launch options (ROM path, --fullscreen, --movie, --patch, --cheat, --speed, --volume, --settings, etc.)
std::optional<nespole::desktop::DesktopLaunchRequest> parse_desktop_args(
    std::span<const std::filesystem::path> args, std::ostream& err);

}
