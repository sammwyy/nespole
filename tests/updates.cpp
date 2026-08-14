#include "services/updates.hpp"

#include <iostream>

int main(int argc, char** argv) {
    using nespole::gui::newer_version;
    if (argc == 2 && std::string_view(argv[1]) == "--live") {
        const auto latest = nespole::gui::check_latest_release();
        std::cout << (latest ? "Update available: v" + *latest : "No update available") << '\n';
        return 0;
    }
    struct Case { std::string_view current, tag, latest; };
    const Case cases[]{
        {"0.1.0", "v0.10.0", "0.10.0"},
        {"1.1.0", "v1.1.1", "1.1.1"},
        {"1.0.0", "v2.0.0+build.2", "2.0.0+build.2"},
        {"1.0.0-beta.2", "v1.0.0-beta.11", "1.0.0-beta.11"},
        {"1.0.0-beta", "v1.0.0", "1.0.0"},
        {"1.0.0-beta", "v1.0.0-beta.1", "1.0.0-beta.1"},
        {"1.0.0-1", "v1.0.0-beta", "1.0.0-beta"},
        {"1.0.0", "v1.0.0-beta", ""},
        {"1.0.0", "v1.0.0+build.2", ""},
        {"1.0.0", "v0.99.99", ""},
        {"1.0.0-beta.11", "v1.0.0-beta.2", ""},
        {"1.0.0", "v2.0.0-beta.01", ""},
        {"1.0.0", "v02.0.0", ""},
        {"1.0.0", "latest", ""},
        {"1.0.0", "v2.0", ""},
        {"invalid", "v2.0.0", ""},
    };
    for (const auto& [current, tag, expected] : cases) {
        if (newer_version(current, tag).value_or("") != expected) {
            std::cerr << "Unexpected update for " << current << " and " << tag << '\n';
            return 1;
        }
    }
}
