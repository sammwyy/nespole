#include "cli/commands.hpp"
#include "version.hpp"

#ifdef NESPOLE_BUILD_DESKTOP
#include "ui/app.hpp"
#endif

#if defined(_WIN32) && defined(NESPOLE_BUILD_DESKTOP)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <filesystem>
#include <iostream>
#include <vector>

namespace {

template <class Char>
int dispatch(int argc, Char** argv) {
    std::vector<std::filesystem::path> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    for (const auto& arg : args) {
        if (arg == "--version" || arg == "-v") {
            std::cout << "Nespole " NESPOLE_VERSION "\n";
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            nespole::cli::usage(std::cout);
            return 0;
        }
    }

    if (nespole::cli::is_headless_command(args)) {
        return nespole::cli::run_headless(args);
    }

#ifdef NESPOLE_BUILD_DESKTOP
    auto request = nespole::cli::parse_desktop_args(args, std::cerr);
    if (!request) {
        nespole::cli::usage(std::cerr);
        return 2;
    }
#ifdef _WIN32
    DWORD console_process{};
    if (GetConsoleProcessList(&console_process, 1) == 1) FreeConsole();
#endif
    return nespole::desktop::launch_wx_desktop(*request);
#else
    nespole::cli::usage(std::cerr);
    return 2;
#endif
}

}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    return dispatch(argc, argv);
}
