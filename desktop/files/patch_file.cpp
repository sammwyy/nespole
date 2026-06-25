#include "patch_file.hpp"

#include <fstream>

namespace nespole {
namespace {
constexpr std::size_t max_patch = 128 * 1024 * 1024;

std::nullopt_t fail(std::string& error, const char* message) {
    error = message;
    return std::nullopt;
}
}

std::optional<std::vector<std::uint8_t>> apply_patch_file(std::span<const std::uint8_t> rom,
    const std::filesystem::path& file, std::string& error) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || !std::filesystem::is_regular_file(file, ec))
        return fail(error, "Could not open patch file");
    if (size > max_patch) return fail(error, "Patch file exceeds 128 MiB");
    std::ifstream in(file, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!in || (size && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))))
        return fail(error, "Could not read patch file");
    return apply_patch(rom, bytes, error);
}

}
