#include "updates.hpp"
#include "http.hpp"
#include "version.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <regex>
#include <thread>


namespace nespole::gui {
namespace {
constexpr auto max_response = 1024 * 1024;

bool numeric(std::string_view id) {
    return id.find_first_not_of("0123456789") == std::string_view::npos;
}
std::string_view pop_id(std::string_view& ids) {
    const auto dot = ids.find('.');
    const auto id = ids.substr(0, dot);
    ids.remove_prefix(dot == std::string_view::npos ? ids.size() : dot + 1);
    return id;
}
bool valid_prerelease(std::string_view ids) {
    while (!ids.empty()) {
        const auto id = pop_id(ids);
        if (id.size() > 1 && id.front() == '0' && numeric(id)) return false;
    }
    return true;
}
auto compare_number(std::string_view a, std::string_view b) {
    return a.size() == b.size() ? a <=> b : a.size() <=> b.size();
}
bool newer_prerelease(std::string_view current, std::string_view latest) {
    if (current.empty()) return false;
    if (latest.empty()) return true;
    while (!current.empty() && !latest.empty()) {
        const auto a = pop_id(current), b = pop_id(latest);
        if (a == b) continue;
        if (numeric(a) && numeric(b)) return compare_number(b, a) > 0;
        if (numeric(a) != numeric(b)) return numeric(a);
        return b > a;
    }
    return !latest.empty();
}

}

std::optional<std::string> newer_version(std::string_view current, std::string_view tag) {
    if (!tag.starts_with('v') || current.size() > 255 || tag.size() > 255) return {};
    tag.remove_prefix(1);
    const std::regex semver(
        R"((0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?)");
    std::match_results<std::string_view::const_iterator> a, b;
    if (!std::regex_match(current.begin(), current.end(), a, semver) ||
        !std::regex_match(tag.begin(), tag.end(), b, semver)) return {};
    const auto view = [](const auto& match, std::size_t index) {
        return std::string_view(match[index].first, match[index].second);
    };
    const auto pre_a = view(a, 4), pre_b = view(b, 4);
    if (!valid_prerelease(pre_a) || !valid_prerelease(pre_b)) return {};
    for (std::size_t i = 1; i <= 3; ++i) {
        const auto order = compare_number(view(b, i), view(a, i));
        if (order > 0) return std::string(tag);
        if (order < 0) return {};
    }
    if (newer_prerelease(pre_a, pre_b)) return std::string(tag);
    return {};
}

std::optional<std::string> check_latest_release() {
    const auto response = https_get("api.github.com","/repos/sammwy-ttv/nespole/releases/latest",max_response);
    if (response.status != 200) return {};
    const auto json = nlohmann::json::parse(response.body, nullptr, false);
    if (!json.is_object()) return {};
    const auto tag = json.find("tag_name");
    if (tag == json.end() || !tag->is_string()) return {};
    return newer_version(NESPOLE_VERSION, tag->get_ref<const std::string&>());
}

UpdateCheck::UpdateCheck() {
    try {
        std::packaged_task task([] {
            try { return check_latest_release(); }
            catch (...) { return std::optional<std::string>{}; }
        });
        pending_ = task.get_future();
        std::thread(std::move(task)).detach();
    } catch (const std::system_error&) { pending_ = {}; }
}

const std::optional<std::string>& UpdateCheck::latest() {
    if (pending_.valid() && pending_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        latest_ = pending_.get();
    return latest_;
}
}
