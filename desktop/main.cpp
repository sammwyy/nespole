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

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <vector>

namespace {

#if defined(_WIN32) && defined(NESPOLE_BUILD_DESKTOP)
void ensure_cli_stdio() {
    const auto valid_handle = [](DWORD which) {
        const HANDLE h = GetStdHandle(which);
        return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
    };
    const bool has_out = valid_handle(STD_OUTPUT_HANDLE);
    const bool has_err = valid_handle(STD_ERROR_HANDLE);
    if (has_out && has_err) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
#ifdef _MSC_VER
        FILE* fp = nullptr;
        if (!has_out) freopen_s(&fp, "CONOUT$", "w", stdout);
        if (!has_err) freopen_s(&fp, "CONOUT$", "w", stderr);
#else
        if (!has_out) std::freopen("CONOUT$", "w", stdout);
        if (!has_err) std::freopen("CONOUT$", "w", stderr);
#endif
        std::ios::sync_with_stdio(true);
        std::cout.clear();
        std::cerr.clear();
    }
}
#else
void ensure_cli_stdio() {}
#endif

template <class Char>
int dispatch(int argc, Char** argv) {
    std::vector<std::filesystem::path> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    for (const auto& arg : args) {
        if (arg == "--version" || arg == "-v") {
            ensure_cli_stdio();
            std::cout << "Nespole " NESPOLE_VERSION "\n";
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            ensure_cli_stdio();
            nespole::cli::usage(std::cout);
            return 0;
        }
    }

    if (nespole::cli::is_headless_command(args)) {
        ensure_cli_stdio();
        return nespole::cli::run_headless(args);
    }

#ifdef NESPOLE_BUILD_DESKTOP
    std::ostringstream err_buf;
    auto request = nespole::cli::parse_desktop_args(args, err_buf);
    if (!request) {
        ensure_cli_stdio();
        std::cerr << err_buf.str();
        nespole::cli::usage(std::cerr);
        return 2;
    }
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
