#include "png.hpp"

#include <algorithm>
#include <fstream>
#include <string_view>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;

void big(Bytes& out, std::uint32_t value) {
    for (int shift : {24, 16, 8, 0}) out.push_back(value >> shift);
}
std::uint32_t crc32(std::span<const std::uint8_t> data) {
    std::uint32_t crc = 0xffffffff;
    for (const auto v : data) {
        crc ^= v;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
void chunk(Bytes& out, std::string_view name, std::span<const std::uint8_t> data) {
    big(out, data.size());
    const auto start = out.size();
    out.insert(out.end(), name.begin(), name.end());
    out.insert(out.end(), data.begin(), data.end());
    big(out, crc32(std::span(out).subspan(start)));
}
}

bool write_png(const std::filesystem::path& path, int width, int height,
               std::span<const std::uint8_t> pixels) {
    if (width <= 0 || height <= 0) return false;
    const auto stride = std::size_t(width) * 4;
    if (pixels.size() / stride != std::size_t(height) || pixels.size() % stride) return false;
    Bytes raw;
    raw.reserve(pixels.size() + height);
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        const auto row = pixels.subspan(y * stride, stride);
        raw.insert(raw.end(), row.begin(), row.end());
    }
    Bytes zlib{0x78, 0x01};
    for (std::size_t start = 0; start < raw.size();) {
        const auto end = std::min(raw.size(), start + 65535);
        const auto n = end - start;
        zlib.push_back(end == raw.size());
        zlib.push_back(n);
        zlib.push_back(n >> 8);
        zlib.push_back(~n);
        zlib.push_back(~n >> 8);
        zlib.insert(zlib.end(), raw.begin() + start, raw.begin() + end);
        start = end;
    }
    std::uint32_t a = 1, b = 0;
    for (const auto v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    big(zlib, (b << 16) | a);

    Bytes png{137,80,78,71,13,10,26,10};
    Bytes header;
    big(header, width);
    big(header, height);
    header.insert(header.end(), {8,6,0,0,0});
    chunk(png, "IHDR", header);
    chunk(png, "IDAT", zlib);
    chunk(png, "IEND", {});
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.data()), png.size());
    out.close();
    return bool(out);
}
