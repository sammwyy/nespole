#pragma once

#include <future>
#include <optional>
#include <string>
#include <string_view>

namespace nespole::gui {
std::optional<std::string> newer_version(std::string_view current, std::string_view tag);
std::optional<std::string> check_latest_release();

class UpdateCheck {
public:
    UpdateCheck();
    const std::optional<std::string>& latest();
private:
    std::future<std::optional<std::string>> pending_;
    std::optional<std::string> latest_;
};
}
