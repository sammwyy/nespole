#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace nespole::gui {
enum class CoverSystem { Nes, Snes, Famicom, Fds };

struct ConsoleBadge {
    std::string_view label;
    std::uint32_t color;
};

CoverSystem cover_system(std::string_view extension, std::string_view stem);
ConsoleBadge console_badge(CoverSystem);
std::vector<std::string> cover_asset_paths(CoverSystem, std::string_view stem);
bool cover_miss_is_fresh(const std::filesystem::path& file);

struct CoverImage {
    int width{}, height{};
    std::vector<std::uint8_t> rgba;
};

class CoverLoader {
public:
    struct Result { std::string key; CoverImage image; };
    explicit CoverLoader(std::filesystem::path cache);
    ~CoverLoader();
    void set_online(bool online);
    bool request(std::string key, CoverSystem system, std::string stem);
    std::deque<Result> take_results();
private:
    struct Job { std::string key, stem; CoverSystem system; unsigned generation; bool online; };
    bool current(const Job&);
    CoverImage load(const Job&);
    void run();

    std::filesystem::path cache_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Job> jobs_;
    std::deque<Result> results_;
    unsigned generation_{};
    bool online_{}, stopping_{};
    std::thread worker_;
};
}
