#include "files/battery_file.hpp"
#include "mapper_harness.hpp"
#include "nes/datach.hpp"

#include <algorithm>
#include <iostream>

namespace nespole::nes {

struct MapperBusTestAccess {
    static Cartridge& cartridge(Nes& nes) { return nes.cart_; }
};

}

namespace {
using namespace mapper_test;
using namespace nespole::nes;
using nespole::BatteryFile;
namespace fs = std::filesystem;

Cartridge& cart(Runner& run) { return MapperBusTestAccess::cartridge(run.nes); }

void write(Runner& run, std::uint16_t address, std::uint8_t data) {
    cart(run).write_cpu(address, data, 0);
}

void ppu_address(Runner& run, std::uint16_t address) {
    cart(run).ppu_bus({address, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
}

void clock(Runner& run, unsigned count) {
    while (count--) cart(run).clock_m2(0);
}

void banking() {
    for (const auto& [mapper, sub] : {std::pair{16u, 0u}, {16, 1}, {16, 2}, {16, 3}, {16, 4}, {16, 5},
                                    {153, 0}, {157, 0}, {159, 0}}) {
        const bool jump = mapper == 153 || sub == 3;
        const bool datach = mapper == 157 || sub == 2;
        Runner run(make_rom({.mapper = mapper, .submapper = sub, .prg_size = jump ? 0x80000u : 0x40000u,
                             .chr_size = jump || datach ? 0u : 0x40000u,
                             .flags = jump ? 2u : 0u, .prg_ram = jump ? 0x70u : 0u}).bytes);
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 30, "Bandai power-on PRG windows");
        write(run, 0x7ff8, 2);
        require(run.cpu(0x8000) == ((mapper == 16 && (sub == 0 || sub == 4)) ? 4 : 0),
                "Only FCG and legacy respond to the low register mirrors");
        write(run, 0xcff8, 0xf3);
        require(run.cpu(0x8000) == ((sub == 4) ? 4 : 6), "LZ93D50 high mirrors and four PRG bits");
        const auto base = sub == 4 ? 0x6000 : 0x8000;
        constexpr unsigned pairs[]{0xa, 0xc, 0, 0xf};
        if (jump) {
            write(run, 0x8000, 1);
            require(run.cpu(0x8000) == 38 && run.cpu(0xc000) == 62, "Mapper 153 outer bank affects both windows");
            ppu_address(run, 0x400);
            require(run.cpu(0x8000) == 6 && run.cpu(0xc000) == 30, "PPU A10/A11 select the PRG outer bit");
            write(run, 0x8005, 1);
            require(run.cpu(0xc000) == 30, "Grounded PPU A12 makes registers 4–7 unused");
            require(!cart(run).peek_cpu(0x6000).mask, "Mapper 153 SRAM is disabled at power-on");
            write(run, 0x800d, 0x20);
            write(run, 0x6123, 0x47);
            write(run, 0x800d, 0);
            write(run, 0x6123, 0x58);
            write(run, 0x800d, 0x20);
            require(run.cpu(0x6123) == 0x47 && run.nes.battery_ram()[0x123] == 0x47,
                    "Mapper 153 SRAM enable gates reads and writes");
        }
        if (jump || datach) {
            require(run.nes.debug_write(MemorySpace::Ppu, 0x0400, 0x32) && run.ppu(0x0400) == 0x32 &&
                    run.ppu(0) == 0, "Mapper 153/Datach have unbanked CHR RAM");
        } else {
            for (unsigned i = 0; i < 8; ++i) write(run, base + i, 240 + i);
            for (unsigned i = 0; i < 8; ++i)
                require(run.ppu(i * 0x400) == 240 + i, "Each of the eight CHR banks is independent");
        }
        for (unsigned mode = 0; mode < 4; ++mode) {
            write(run, base + 9, mode);
            unsigned result{};
            for (unsigned i = 0; i < 4; ++i) result |= (cart(run).nametable(0x2000 + 0x400 * i) >> 10) << i;
            require(result == pairs[mode], "Bandai nametable mode");
        }
    }
    Nes nes;
    std::string error;
    require(!nes.load_rom(make_rom({.mapper = 16, .submapper = 6}).bytes, error), "Unassigned submapper remains unsupported");
}

void irq() {
    for (auto [sub, base] : {std::pair{0u, 0x6000}, {0, 0x8000}, {4, 0x6000}, {5, 0x8000}}) {
        Runner run(make_rom({.mapper = 16, .submapper = sub}).bytes);
        const auto tick = [&] { cart(run).clock_m2(0); };
        write(run, base + 11, 2);
        write(run, base + 12, 0);
        write(run, base + 10, 1);
        tick();
        write(run, base + 11, 3);
        tick();
        require(!run.nes.mapper_irq(), "Bandai IRQ cannot assert before zero");
        const auto checkpoint = run.save();
        tick();
        if (base == 0x6000) {
            require(!run.nes.mapper_irq(), "FCG writes the live counter");
            tick();
            require(!run.nes.mapper_irq(), "FCG counts down to zero");
            tick();
            require(run.nes.mapper_irq(), "FCG asserts at zero");
        } else require(run.nes.mapper_irq(), "LZ93D50 counts from the previously loaded latch");
        const auto end = run.save();
        run.restore(checkpoint);
        tick();
        if (base == 0x6000) { tick(); tick(); }
        require(run.save() == end, "IRQ countdown restores exactly");
        write(run, base + 10, 0);
        require(!run.nes.mapper_irq(), "IRQ control acknowledges the IRQ");
        write(run, base + 11, 0);
        write(run, base + 12, 0);
        write(run, base + 10, 1);
        require(run.nes.mapper_irq(), "Enabling a zero counter asserts immediately");
    }
}

void jump2_sram() {
    for (auto spec : {RomSpec{.mapper = 153, .chr_size = 0, .flags = 2, .prg_ram = 0x70},
                      RomSpec{.mapper = 153, .chr_size = 0, .format = RomFormat::INes, .flags = 2},
                      RomSpec{.mapper = 16, .submapper = 3, .chr_size = 0, .flags = 2, .prg_ram = 0x70}}) {
        auto image = make_rom(spec);
        Runner run(image.bytes);
        require(run.nes.battery_ram().size() == 8192 &&
                std::ranges::all_of(run.nes.battery_ram(), [](auto byte) { return byte == 0xff; }),
                "Fresh Famicom Jump II SRAM powers up to FF");
        const Bytes saved(8192, 0);
        require(run.nes.load_battery_file(saved), "An existing all-zero Jump II save is still accepted");
        run.nes.power();
        require(std::ranges::equal(run.nes.battery_ram(), saved), "Power cycle preserves a loaded Jump II save");

        image.bytes[6] |= 4;
        image.bytes.insert(image.bytes.begin() + 16, RomHeader::trainer_size, 0);
        Runner with_trainer(image.bytes);
        write(with_trainer, 0x800d, 0x20);
        require(with_trainer.cpu(0x6fff) == 0xff && with_trainer.cpu(0x7000) == 0 &&
                with_trainer.cpu(0x71ff) == 0 && with_trainer.cpu(0x7200) == 0xff,
                "Fresh SRAM fill preserves trainer bytes");
    }
}

class Wire {
public:
    explicit Wire(Runner& run, bool child = false, bool ppu_clock = false)
        : run_(run), child_(child), ppu_clock_(ppu_clock) {
        if (ppu_clock_) write(run_, 0x8001, 8);
    }

    void start() { pins(false, true); pins(true, true); pins(true, false); pins(false, false); }
    void stop() { pins(false, false); pins(true, false); pins(true, true); pins(false, true); }

    bool send(std::uint8_t byte) {
        for (int bit = 7; bit >= 0; --bit) {
            const bool level = (byte >> bit) & 1;
            pins(false, level);
            pins(true, level);
            pins(false, level);
        }
        pins(false, true, true);
        pins(true, true, true);
        const auto ack = !level();
        pins(false, true, true);
        return ack;
    }

    std::uint8_t read(bool ack) {
        std::uint8_t byte{};
        for (unsigned i = 0; i < 8; ++i) {
            pins(true, true, true);
            byte = (byte << 1) | level();
            pins(false, true, true);
        }
        pins(false, !ack);
        pins(true, !ack);
        pins(false, !ack);
        pins(false, true);
        return byte;
    }

private:
    bool level() const { return (cart(run_).peek_cpu(0x7fff).value & 0x10) != 0; }

    void pins(bool scl, bool sda, bool input = false) {
        if (ppu_clock_) ppu_address(run_, scl ? 0x400 : 0);
        else if (child_) write(run_, 0x8000, scl ? 8 : 0);
        write(run_, 0x800d, (!child_ && scl ? 0x20 : 0) | (input ? 0x80 : sda ? 0x40 : 0));
    }

    Runner& run_;
    bool child_, ppu_clock_;
};

void write_page(Wire& bus, bool one, unsigned address, std::span<const std::uint8_t> data) {
    bus.start();
    require(bus.send(one ? address << 1 : 0xa0), "EEPROM ACKs its write command");
    if (!one) require(bus.send(address), "X24C02 ACKs its byte address");
    for (const auto byte : data) require(bus.send(byte), "EEPROM ACKs data");
    bus.stop();
}

void begin_read(Wire& bus, bool one, unsigned address) {
    bus.start();
    if (!one) {
        require(bus.send(0xa0) && bus.send(address), "X24C02 random-read dummy write");
        bus.start();
    }
    require(bus.send(one ? (address << 1) | 1 : 0xa1), "EEPROM ACKs its read command");
}

void eeprom(const fs::path& root) {
    for (auto spec : {RomSpec{.mapper = 16, .format = RomFormat::INes, .flags = 2},
                      RomSpec{.mapper = 16, .submapper = 5, .flags = 2, .prg_ram = 0x20},
                      RomSpec{.mapper = 16, .submapper = 1, .flags = 2, .prg_ram = 0x10},
                      RomSpec{.mapper = 159, .flags = 2, .prg_ram = 0x10}}) {
        const auto image = make_rom(spec);
        const bool one = spec.prg_ram == 0x10;
        Runner run(image.bytes);
        Wire bus(run);
        require(cart(run).peek_cpu(0x7fff).mask == 0x10, "Serial read drives only D4");
        if (!one) {
            bus.start();
            require(!bus.send(0xa2), "X24C02 rejects another device address");
            bus.stop();
        }
        const unsigned address = one ? 0x7f : 0xff;
        write_page(bus, one, address, std::array<std::uint8_t, 2>{0x49, 0xb6});
        bus.start();
        require(!bus.send(one ? address << 1 : 0xa0), "Busy EEPROM does not ACK");
        bus.stop();
        const auto busy = run.save();
        clock(run, 8948);
        bus.start();
        require(!bus.send(one ? address << 1 : 0xa0), "EEPROM is busy until its write cycle completes");
        bus.stop();
        run.restore(busy);
        clock(run, 8949);
        begin_read(bus, one, address - 3);
        const auto state = run.save();
        require(bus.read(true) == 0xb6 && bus.read(false) == 0xff, "Page-write wrapping and sequential read");
        run.restore(state);
        require(bus.read(true) == 0xb6 && bus.read(false) == 0xff, "EEPROM resumes mid-transaction after restore");
        bus.stop();
        BatteryFile file(root / "bandai.sav");
        require(file.save(run.nes), "Write EEPROM battery file");
        Runner reloaded(image.bytes);
        require(file.load(reloaded.nes), "Load EEPROM battery into a fresh console");
        Wire read_bus(reloaded);
        begin_read(read_bus, one, address);
        require(read_bus.read(true) == 0x49 && read_bus.read(false) == 0xff, "EEPROM read wraps at its own capacity");
    }
    Runner absent(make_rom({.mapper = 16, .submapper = 5, .flags = 2}).bytes);
    require(!cart(absent).peek_cpu(0x6000).mask && !absent.nes.battery_file_size(),
            "NES 2.0 battery flag alone does not install an EEPROM");
    std::cout << "X24C01/X24C02 ACK, page wrapping, write timing, state and battery-file round-trip verified\n";
}

void datach(const fs::path& root) {
    auto image = make_rom({.mapper = 157, .chr_size = 0, .flags = 2, .prg_ram = 0x10});
    Runner run(image.bytes);
    Wire base(run), child(run, true);
    write_page(base, false, 0x33, std::array<std::uint8_t, 1>{0x37});
    write_page(child, true, 0x33, std::array<std::uint8_t, 1>{0x42});
    const auto shared_path = root / "datach.eeprom";
    BatteryFile file(root / "child.sav", shared_path);
    require(file.save(run.nes) && fs::file_size(shared_path) == 256, "Datach writes separate base and child saves");
    Runner reloaded(image.bytes);
    require(file.load(reloaded.nes), "Datach reloads both devices");
    Wire reloaded_child(reloaded, true, true);
    begin_read(reloaded_child, true, 0x33);
    require(reloaded_child.read(false) == 0x42, "Datach child EEPROM persists separately");
    const auto other = make_rom({.mapper = 16, .submapper = 2, .chr_size = 0});
    Runner second_title(other.bytes);
    BatteryFile other_file(root / "second-title.sav", shared_path);
    require(other_file.load(second_title.nes) && second_title.nes.battery_file_size() == 0,
            "Another Datach title loads shared storage without a child");
    Wire shared(second_title);
    begin_read(shared, false, 0x33);
    require(shared.read(false) == 0x37, "Datach base EEPROM is shared across titles");

    const auto unused_path = root / "unused-datach.eeprom";
    BatteryFile unused(root / "unused.sav", unused_path);
    Runner idle(other.bytes);
    require(unused.load(idle.nes) && unused.save(idle.nes) && !fs::exists(unused_path),
            "Idle Datach does not create a shared save");
    auto newer = Bytes(run.nes.datach_base_eeprom().begin(), run.nes.datach_base_eeprom().end());
    newer[0x33] = 0x58;
    require(run.nes.load_datach_base_eeprom(newer), "Update base EEPROM in another session");
    require(file.save(run.nes) && other_file.save(second_title.nes), "Both Datach sessions can save");
    require(file.load(reloaded.nes) && reloaded.nes.datach_base_eeprom()[0x33] == 0x58,
            "Idle Datach does not overwrite a newer shared save");
    newer[0x33] = 0x37;
    require(reloaded.nes.load_datach_base_eeprom(newer) && file.save(reloaded.nes),
            "A later change writes shared EEPROM");
    require(other_file.load(idle.nes) && idle.nes.datach_base_eeprom()[0x33] == 0x37,
            "Later shared write is visible to another title");

    std::string error;
    const auto swap = run.nes.swap_cartridge(other.bytes, error);
    require(swap && run.nes.datach_base_eeprom()[0x33] == 0x58, "Datach base data survives child cartridge swap");

    const auto scan = [&](std::string_view digits, std::string_view bars) {
        auto* reader = dynamic_cast<BarcodeReader*>(run.nes.peripheral(PeripheralKind::BarcodeReader));
        require(reader && reader->scan(digits) && !reader->scan("123+x78"), "Datach barcode validates digits");
        const auto bit = [&] { return (cart(run).peek_cpu(0x6000).value & 8) != 0; };
        const auto ticks = [&](unsigned count) { clock(run, count); };
        require(cart(run).peek_cpu(0x6000).mask == 0x18 && bit(), "Datach drives D3 and D4");
        ticks(33'000 - 1);
        require(bit(), "Datach leading quiet zone is 33 cells");
        const auto state = run.save();
        for (char bar : bars) {
            ticks(1);
            require(bit() == (bar == '0'), "Datach emits the expected EAN guard, digit and check bits");
            ticks(999);
        }
        ticks(1);
        require(bit(), "Datach trailing quiet zone");
        ticks(32'000);
        require(!bit(), "Datach ends transmission");
        run.restore(state);
        ticks(1);
        require(!bit(), "Datach restores a partially transmitted bit");
    };
    scan("1234567", "101" "0011001" "0010011" "0111101" "0100011" "01010"
                    "1001110" "1010000" "1000100" "1110010" "101");
    scan("4006381333930", "101" "0001101" "0100111" "0101111" "0111101" "0001001" "0110011" "01010"
                         "1000010" "1000010" "1000010" "1110100" "1000010" "1100110" "101");
    std::cout << "Datach shared/base and child EEPROM persistence; EAN-8 and EAN-13 bit streams verified\n";
}

void datach_save_failure(const fs::path& root) {
    const auto image = make_rom({.mapper = 157, .chr_size = 0, .flags = 2, .prg_ram = 0x10});
    Runner run(image.bytes);
    Wire base(run), child(run, true);
    write_page(base, false, 0x33, std::array<std::uint8_t, 1>{0x51});
    write_page(child, true, 0x33, std::array<std::uint8_t, 1>{0x62});

    const auto shared_path = root / "retry-datach.eeprom";
    auto blocked = shared_path;
    blocked += ".tmp";
    fs::create_directories(blocked);
    const auto child_path = root / "independent-child.sav";
    BatteryFile file(child_path, shared_path);
    require(!file.save(run.nes) && file.path() == shared_path, "Shared EEPROM failure is reported");
    Runner reloaded(image.bytes);
    BatteryFile cartridge_only(child_path);
    require(cartridge_only.load(reloaded.nes) && reloaded.nes.battery_ram()[0x33] == 0x62,
            "Child EEPROM is written even when the shared write fails");

    require(fs::remove(blocked) && file.save(run.nes) && file.load(reloaded.nes) &&
            reloaded.nes.datach_base_eeprom()[0x33] == 0x51, "Failed shared EEPROM writes remain retryable");
}
}

int main(int argc, char** argv) {
    try {
        require(argc == 2, "Expected a Bandai test directory");
        banking();
        irq();
        jump2_sram();
        eeprom(argv[1]);
        datach(argv[1]);
        datach_save_failure(argv[1]);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
