#include "files/mods.hpp"
#include "common/rom_id.hpp"
#include "common/rom_size.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace {
using Bytes = std::vector<std::uint8_t>;
using namespace nespole;
namespace fs = std::filesystem;

void require(bool ok, const char* reason) {
    if (!ok) { std::cerr << reason << '\n'; std::exit(1); }
}

void append_crc(Bytes& out, std::span<const std::uint8_t> bytes) {
    const auto checksum = crc32(bytes);
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::uint8_t>(checksum >> shift));
}

void checksums(Bytes& out, const Bytes& source, const Bytes& target) {
    append_crc(out, source);
    append_crc(out, target);
    append_crc(out, out);
}

void number(Bytes& out, std::size_t n) {
    for (;;) {
        const auto digit = static_cast<std::uint8_t>(n & 127);
        n >>= 7;
        if (!n) { out.push_back(digit | 128); return; }
        out.push_back(digit);
        --n;
    }
}

void patch_full_size_nes_rom() {
    constexpr std::size_t rom_size = 64 * 1024 * 1024 + 16 + 512;
    Bytes source;
    source.reserve(rom_size + 1);
    source.resize(rom_size);
    const Bytes header{'N', 'E', 'S', 0x1a, 104, 0, 0x95, 0x98, 1, 15, 0, 7, 0, 0, 0, 0};
    std::copy(header.begin(), header.end(), source.begin());
    auto target = source;
    target.back() = 0x42;
    Bytes bps{'B', 'P', 'S', '1'};
    number(bps, rom_size);
    number(bps, rom_size);
    number(bps, 0);
    number(bps, (rom_size - 2) * 4); // Copy all but the final byte.
    number(bps, 1);
    bps.push_back(target.back());
    checksums(bps, source, target);

    std::string error;
    require(apply_patch(source, bps, error) == target && error.empty(),
            "Patch a 64 MiB NES PRG with a header and trainer");
    Bytes oversized{'B', 'P', 'S', '1'};
    number(oversized, 0);
    number(oversized, max_rom_file_size + 1);
    number(oversized, 0);
    checksums(oversized, {}, {});
    require(!apply_patch({}, oversized, error) && error.find("size limit") != std::string::npos,
            "Reject ROMs beyond the shared file size limit");
}

void write(const fs::path& file, const Bytes& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    require(bool(out), "Write test patch");
}

struct Temp {
    fs::path path = fs::temp_directory_path() /
        ("nespole-patch-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { require(fs::create_directory(path), "Create patch test directory"); }
    ~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};
}

int main() {
    patch_full_size_nes_rom();
    std::string error;
    const Bytes source{1,2,3,4};
    const Bytes crc_text{'1','2','3','4','5','6','7','8','9'};
    require(crc32(crc_text) == 0xcbf43926 && crc32({}) == 0, "CRC-32 standard vectors");

    const Bytes ips{'P','A','T','C','H', 0,0,1, 0,1, 9, 0,0,5, 0,0, 0,3, 8, 'E','O','F'};
    require(detect_patch(ips) == PatchFormat::IPS &&
            apply_patch(source, ips, error) == Bytes{1,9,3,4,0,8,8,8} && error.empty(), "IPS data, RLE and growth");
    auto shortened = ips;
    shortened.insert(shortened.end(), {0,0,6});
    require(apply_patch(source, shortened, error) == Bytes{1,9,3,4,0,8}, "IPS truncate footer");
    require(apply_patch({}, Bytes{'P','A','T','C','H','E','O','F'}, error) == Bytes{}, "Empty IPS patch and source");
    require(!apply_patch(source, Bytes{'P','A','T','C','H', 0,0,0, 0,0, 0,0, 1, 'E','O','F'}, error)
            && !error.empty(), "Reject empty IPS RLE record");
    shortened.pop_back();
    require(!apply_patch(source, shortened, error) && !error.empty(), "Reject partial IPS footer");
    require(!apply_patch(source, std::span(ips).first(11), error) && !error.empty(), "Reject missing IPS EOF");
    require(detect_patch(Bytes{0,1}) == PatchFormat::Unknown &&
            !apply_patch(source, {}, error) && !error.empty(), "Reject unknown and empty patch files");

    const Bytes bps_target{1,2,7,3,4,2,7,3,4,2,7,3,4,2};
    Bytes bps{'B','P','S','1', 0x84,0x8e,0x81,'x', 0x84, 0x81,7, 0x86,0x84, 0x82,0x87, 0x9f,0x84};
    checksums(bps, source, bps_target);
    require(detect_patch(bps) == PatchFormat::BPS &&
            apply_patch(source, bps, error) == bps_target && error.empty(),
            "BPS all four actions, metadata, negative offsets and overlapping target copy");
    Bytes overflow{'B','P','S','1',0x84};
    overflow.insert(overflow.end(), 20, 0x7f);
    checksums(overflow, source, bps_target);
    require(!apply_patch(source, overflow, error) && !error.empty(), "Reject BPS varint overflow");
    Bytes future{'B','P','S','1', 0x84,0x81,0x80, 0x83,0x80};
    checksums(future, source, Bytes{1});
    require(!apply_patch(source, future, error) && !error.empty(), "Reject BPS copying unwritten target bytes");

    const Bytes ups_target{1,8,3,4,5};
    Bytes ups{'U','P','S','1', 0x84,0x85, 0x81,10,0, 0x81,5,0};
    checksums(ups, source, ups_target);
    require(detect_patch(ups) == PatchFormat::UPS &&
            apply_patch(source, ups, error) == ups_target && error.empty(), "UPS multiple XOR records and growth");
    Bytes large(130);
    large.back() = 9;
    Bytes ups_shrink{'U','P','S','1'};
    number(ups_shrink, large.size());
    number(ups_shrink, 1);
    number(ups_shrink, 129);
    ups_shrink.insert(ups_shrink.end(), {9,0});
    checksums(ups_shrink, large, Bytes{0});
    require(apply_patch(large, ups_shrink, error) == Bytes{0}, "UPS truncation and multi-byte varints");
    Bytes unterminated{'U','P','S','1', 0x84,0x84, 0x80,5};
    checksums(unterminated, source, source);
    require(!apply_patch(source, unterminated, error) && !error.empty(), "Reject unterminated UPS XOR record");

    for (const auto* patch : {&bps, &ups}) {
        require(!apply_patch(Bytes{0,2,3,4}, *patch, error) && error.find("different ROM") != std::string::npos,
                "Reject wrong source by CRC");
        require(!apply_patch(source, std::span(*patch).first(8), error) && !error.empty(), "Reject truncated CRC footer");
        auto damaged = *patch;
        damaged.back() ^= 1;
        require(!apply_patch(source, damaged, error) && error == "Patch CRC32 mismatch", "Reject corrupted patch CRC");
        damaged.resize(damaged.size() - 8);
        append_crc(damaged, Bytes{0});
        append_crc(damaged, damaged);
        require(!apply_patch(source, damaged, error) && error == "Patched ROM CRC32 mismatch",
                "Reject mismatched target CRC");
    }

    const Temp temp;
    const auto id = rom_id(source);
    require(rom_id({}) == "cbf29ce484222325" && id == "be7a5e775165785d", "Stable padded FNV-1a ROM ID");
    const ModLibrary library(temp.path, id);
    require(library.battery_path(rom_id(Bytes{1})) == library.dir() / "saves" / (rom_id(Bytes{1}) + ".srm") &&
            library.battery_path(rom_id(Bytes{1})) != library.battery_path(rom_id(Bytes{2})),
            "Patched battery paths are isolated by effective ROM content");
    require(library.dir() == temp.path / "mods" / id && library.list().empty(), "Empty per-ROM mods folder");
    require(ModLibrary::apply(source, library.list(), error) == source && error.empty(), "Empty mod selection");
    write(temp.path / "z.IPS", ips);
    const Bytes replacement{'P','A','T','C','H', 0,0,1, 0,1,3, 'E','O','F'};
    write(temp.path / "a.ips", replacement);
    write(temp.path / "bad.bps", Bytes{1,2,3});
    require(!library.add(temp.path / "bad.bps", error) && !error.empty(), "Reject invalid patch format on import");
    require(library.add(temp.path / "z.IPS", error) && library.add(temp.path / "a.ips", error), "Import patch files");
    require(!library.add(temp.path / "a.ips", error) && !error.empty(), "Reject duplicate patch name");
    auto mods = library.list();
    require(mods.size() == 2 && mods[0].name == "a.ips" && mods[1].name == "z.IPS" &&
            !mods[0].enabled && !mods[1].enabled && mods[0].format == PatchFormat::IPS, "Sorted disabled imports");
    require(library.set_enabled("z.IPS", true, error) &&
            library.enabled_order() == std::vector<std::string>{"z.IPS"}, "Enable a patch");
    require(library.set_order({"z.IPS","a.ips"}, error) &&
            ModLibrary(temp.path, id).enabled_order() == std::vector<std::string>{"z.IPS","a.ips"},
            "Persist selection and apply order");
    require(!library.set_order({"a.ips","a.ips"}, error) && !error.empty(), "Reject duplicate entries in apply order");
    mods = library.list();
    require(mods[0].enabled && mods[1].enabled &&
            ModLibrary::apply(source, {mods[1],mods[0]}, error) == Bytes{1,3,3,4,0,8,8,8} && error.empty(),
            "Apply enabled patches in supplied order");
    mods[0].enabled = false;
    require(ModLibrary::apply(source, {mods[1],mods[0]}, error) == Bytes{1,9,3,4,0,8,8,8}, "Skip disabled patches");
    require(library.remove("z.IPS", error) && library.list().size() == 1 &&
            library.enabled_order() == std::vector<std::string>{"a.ips"}, "Remove patch and clear its enabled entry");
    require(!library.remove("missing.ips", error) && !error.empty(), "Reject missing patch removal");
    require(!ModLibrary::apply(source, {mods[1]}, error) && error.starts_with("z.IPS:"),
            "File errors identify the patch which failed");
    require(ModLibrary(temp.path, rom_id(Bytes{1})).list().empty(), "Libraries are isolated by ROM content");

    const fs::path unicode_root = temp.path / u8"Año 日本";
    const fs::path unicode_patch = unicode_root / u8"Traducción 日本.ips";
    const auto name_u8 = unicode_patch.filename().u8string();
    const std::string name(name_u8.begin(), name_u8.end());
    require(fs::create_directory(unicode_root), "Create Unicode mods root");
    write(unicode_patch, ips);
    const ModLibrary unicode_library(unicode_root, id);
    require(unicode_library.add(unicode_patch, error) && unicode_library.set_enabled(name, true, error),
            "Import and enable a Unicode patch");
    require(unicode_library.enabled_order() == std::vector<std::string>{name} &&
            ModLibrary::apply(source, unicode_library.list(), error) == Bytes{1,9,3,4,0,8,8,8},
            "Reload and apply a Unicode patch");
}
