#include "covers.hpp"
#include "common/rom_id.hpp"
#include "http.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>

namespace nespole::gui {
namespace {
namespace fs = std::filesystem;
constexpr std::size_t max_png = 4 * 1024 * 1024;
constexpr unsigned max_pending = 64;

std::string sanitized(std::string name) {
    for (auto& ch : name)
        if (std::string_view("&*/:`<>?\\|\"").find(ch) != std::string_view::npos) ch = '_';
    return name;
}

std::string encoded(std::string_view name) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string result;
    for (const unsigned char ch : name) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            std::string_view("-._~").find(ch) != std::string_view::npos) {
            result += static_cast<char>(ch);
        } else {
            result += '%';
            result += hex[ch >> 4];
            result += hex[ch & 15];
        }
    }
    return result;
}

CoverImage decode(const std::string& bytes) {
    CoverImage result;
    const auto* png = reinterpret_cast<const stbi_uc*>(bytes.data());
    const int size = static_cast<int>(bytes.size());
    int w{}, h{}, channels{};
    if (!stbi_info_from_memory(png,size,&w,&h,&channels) || w < 1 || h < 1 || w > 2048 || h > 2048) return {};
    const std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(png,size,&w,&h,&channels,4),stbi_image_free);
    if (!pixels) return {};
    const auto scale = std::max(1,(std::max(w,h)+511)/512);
    result.width = std::max(1,w/scale);
    result.height = std::max(1,h/scale);
    result.rgba.resize(static_cast<std::size_t>(result.width)*result.height*4);
    for (int y=0; y<result.height; ++y)
        for (int x=0; x<result.width; ++x)
            std::copy_n(pixels.get()+4*((y*h/result.height)*w+x*w/result.width),4,
                        result.rgba.begin()+4*(y*result.width+x));
    return result;
}

std::string read_png(const fs::path& file) {
    std::error_code ec;
    const auto size = fs::file_size(file,ec);
    if (ec || size == 0 || size > max_png) return {};
    std::string bytes(static_cast<std::size_t>(size),'\0');
    std::ifstream stream(file,std::ios::binary);
    if (!stream.read(bytes.data(),static_cast<std::streamsize>(size))) return {};
    return bytes;
}

void cache_file(const fs::path& file, std::string_view bytes) {
    std::error_code ec;
    fs::create_directories(file.parent_path(),ec);
    if (ec) return;
    auto temp = file;
    temp += ".tmp";
    std::ofstream stream(temp,std::ios::binary);
    stream.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (stream) fs::rename(temp,file,ec);
    if (!stream || ec) fs::remove(temp,ec);
}
}

CoverSystem cover_system(std::string_view extension, std::string_view stem) {
    if (extension == ".sfc" || extension == ".smc") return CoverSystem::Snes;
    if (extension == ".fds" || extension == ".qd") return CoverSystem::Fds;
    if (stem.find("(Japan)") != std::string_view::npos || stem.find("(Famicom)") != std::string_view::npos)
        return CoverSystem::Famicom;
    return CoverSystem::Nes;
}

ConsoleBadge console_badge(CoverSystem system) {
    switch (system) {
    case CoverSystem::Snes: return {"SNES",0xff754c62};
    case CoverSystem::Famicom: return {"FAMICOM",0xff414078};
    case CoverSystem::Fds: return {"FDS",0xff456b48};
    default: return {"NES",0xff685445};
    }
}

std::vector<std::string> cover_asset_paths(CoverSystem system, std::string_view stem) {
    if (stem.empty() || stem.size() > 255) return {};
    std::string_view repository;
    switch (system) {
    case CoverSystem::Snes: repository = "Nintendo_-_Super_Nintendo_Entertainment_System"; break;
    case CoverSystem::Fds: repository = "Nintendo_-_Family_Computer_Disk_System"; break;
    default: repository = "Nintendo_-_Nintendo_Entertainment_System"; break;
    }
    const auto prefix = "/libretro-thumbnails/"+std::string(repository)+"/master/Named_Boxarts/";
    std::vector<std::string> paths;
    const auto add = [&](const std::string& title) {
        if (title.empty()) return;
        const auto path = prefix+encoded(sanitized(title))+".png";
        if (std::find(paths.begin(),paths.end(),path) == paths.end()) paths.push_back(path);
    };
    add(std::string(stem));
    std::string name(stem);
    while (name.ends_with(']')) {
        const auto tag = name.rfind(" [");
        if (tag == std::string::npos) break;
        name.erase(tag);
    }
    name.erase(name.find_last_not_of(" \t")+1);
    add(name);
    if (name.starts_with("The ")) {
        const auto suffix = name.find(" (");
        name = name.substr(4,suffix == std::string::npos ? suffix : suffix-4)+", The"+
               (suffix == std::string::npos ? std::string{} : name.substr(suffix));
        add(name);
    }
    if (!name.empty() && !name.ends_with(')')) {
        if (system == CoverSystem::Fds || system == CoverSystem::Famicom) add(name+" (Japan)");
        else { add(name+" (USA)"); add(name+" (World)"); }
    }
    return paths;
}

bool cover_miss_is_fresh(const fs::path& file) {
    std::error_code ec;
    const auto modified = fs::last_write_time(file,ec);
    return !ec && modified > fs::file_time_type::clock::now()-std::chrono::days(7);
}

CoverLoader::CoverLoader(fs::path cache) : cache_(std::move(cache)), worker_([this]{ run(); }) {}

CoverLoader::~CoverLoader() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    ready_.notify_one();
    worker_.join();
}

void CoverLoader::set_online(bool online) {
    const std::lock_guard lock(mutex_);
    if (online_ == online) return;
    online_ = online;
    ++generation_;
    jobs_.clear();
    results_.clear();
}

bool CoverLoader::request(std::string key, CoverSystem system, std::string stem) {
    {
        const std::lock_guard lock(mutex_);
        if (jobs_.size() >= max_pending) return false;
        jobs_.push_back({std::move(key),std::move(stem),system,generation_,online_});
    }
    ready_.notify_one();
    return true;
}

std::deque<CoverLoader::Result> CoverLoader::take_results() {
    const std::lock_guard lock(mutex_);
    std::deque<Result> results;
    results.swap(results_);
    return results;
}

bool CoverLoader::current(const Job& job) {
    const std::lock_guard lock(mutex_);
    return !stopping_ && job.generation == generation_;
}

CoverImage CoverLoader::load(const Job& job) {
    const auto paths = cover_asset_paths(job.system,job.stem);
    if (paths.empty()) return {};
    const auto id = rom_id({reinterpret_cast<const std::uint8_t*>(paths[0].data()),paths[0].size()});
    const auto file = cache_/(id+".png"), miss = cache_/(id+".miss");
    if (auto image = decode(read_png(file)); !image.rgba.empty()) return image;
    if (!job.online || cover_miss_is_fresh(miss)) return {};
    for (const auto& path : paths) {
        if (!current(job)) return {};
        const auto response = https_get("raw.githubusercontent.com",path,max_png);
        if (response.status == 404) continue;
        if (response.status != 200) return {};
        auto image = decode(response.body);
        if (!image.rgba.empty()) cache_file(file,response.body);
        return image;
    }
    if (current(job)) cache_file(miss,"404\n");
    return {};
}

void CoverLoader::run() {
    for (;;) {
        std::unique_lock lock(mutex_);
        ready_.wait(lock,[this]{ return stopping_ || !jobs_.empty(); });
        if (stopping_) return;
        auto job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();
        auto image = load(job);
        lock.lock();
        if (!stopping_ && job.generation == generation_) results_.push_back({std::move(job.key),std::move(image)});
    }
}
}
