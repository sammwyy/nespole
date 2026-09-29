#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <bit>

namespace nespole::nes {
namespace {

constexpr auto program_ram = MemoryRegion::Board;
constexpr auto pattern_ram = static_cast<MemoryRegion>(static_cast<unsigned>(MemoryRegion::Board) + 1);
constexpr std::uint16_t startup = 0x5000;

class GameDoctor final : public CloneableMapper<GameDoctor> {
public:
    explicit GameDoctor(const RomHeader& header)
        : CloneableMapper(header), venus_(header.mapper == 562),
          prg_capacity_(header.prg_rom_size > 0x40000 ||
                        (venus_ && std::max(header.chr_rom_size, header.chr_ram_size) <= 0x8000)
                            ? 0x80000 : 0x40000),
          chr_capacity_(venus_ && std::max(header.chr_rom_size, header.chr_ram_size) > 0x8000
                            ? 0x40000 : 0x8000) { power(); }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size <= prg_capacity_ &&
               header.chr_rom_size <= chr_capacity_;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(program_ram, prg_capacity_, false);
        memory.add_board_region(pattern_ram, chr_capacity_, false);
    }

    bool load_trainer(std::span<const std::uint8_t, RomHeader::trainer_size> data) override {
        legacy_trainer_.assign(data.begin(), data.end());
        trainer_init_ = 0x7003;
        return true;
    }

    void load_misc_rom(std::span<const std::uint8_t> data) override {
        if (data.size() < 4) return;
        trainer_load_ = data[0] | (data[1] << 8);
        trainer_init_ = data[2] | (data[3] << 8);
        const auto payload = data.subspan(4, std::min<std::size_t>(data.size() - 4, 0x10000 - trainer_load_));
        trainer_.assign(payload.begin(), payload.end());
    }

    void power() override {
        mode_ = submapper_;
        mirror_ = initial_mirror_ == Mirror::Vertical ? Mirror::Vertical : Mirror::Horizontal;
        prg_protect_ = true;
        wide_prg_ = a17_ = a12_ = false;
        latch_ = chr_ = last_chr_slot_ = 0;
        tgd_mode_ = venus_ ? 3 : 0;
        prg_banks_ = {28, 29, 30, 31};
        chr_banks_ = {0, 1, 2, 3, 4, 5, 6, 7};
        reset();
    }

    void power(CartridgeMemory& memory) override {
        power();
        const auto load_ram = [&](MemoryRegion src, MemoryRegion dst, std::size_t capacity,
                                  std::size_t minimum_loaded) {
            const auto data = memory.bytes(src);
            const auto loaded = std::max(data.size(), minimum_loaded);
            for (std::size_t i = 0; i < capacity; ++i) {
                std::uint8_t value = 0;
                if (i < loaded && !data.empty()) {
                    auto segment = data;
                    auto offset = i & (std::bit_ceil(segment.size()) - 1);
                    while (offset >= segment.size()) {
                        const auto lower = std::bit_floor(segment.size());
                        segment = segment.subspan(lower);
                        offset = (offset - lower) & (std::bit_ceil(segment.size()) - 1);
                    }
                    value = segment[offset];
                }
                memory.write({dst, i, MemoryAccess::Write}, value);
            }
        };
        load_ram(MemoryRegion::PrgRom, program_ram, prg_capacity_, submapper_ == 2 ? 0x40000 : 0x20000);
        load_ram(MemoryRegion::ChrRom, pattern_ram, chr_capacity_, 0);
        apply_trainer(memory, 0x7000, legacy_trainer_, false);
        apply_trainer(memory, trainer_load_, trainer_, false);
    }

    void battery_loaded(CartridgeMemory& memory) override {
        apply_trainer(memory, 0x7000, legacy_trainer_, true);
        apply_trainer(memory, trainer_load_, trainer_, true);
    }

    void reset() override {
        counter_ = venus_ ? 0xffff : 0;
        target_ = disk_phase_ = 0;
        counter_enabled_ = timer_irq_ = disk_enabled_ = disk_irq_ = false;
    }

    std::optional<std::uint16_t> power_on_cpu(std::span<std::uint8_t> ram) const override {
        for (std::size_t i = 0; i < trainer_.size() && trainer_load_ + i < 0x2000; ++i)
            ram[(trainer_load_ + i) & 0x7ff] = trainer_[i];
        return trainer_init_ ? std::optional{startup} : std::nullopt;
    }

    bool inhibit_frame_irq_on_power() const override { return true; }

    std::size_t prg_index(std::uint16_t addr) const override {
        const auto slot = (addr >> 13) & 3;
        if ((tgd_mode_ & 0x80) || wide_prg_) {
            auto bank = prg_banks_[slot];
            if (venus_ && !(tgd_mode_ & 0x80)) bank = (bank & 15) | (a17_ ? 16 : 0);
            return bank_index(bank, 0x2000, addr);
        }
        const bool upper = addr >= 0xc000;
        switch (mode_) {
        case 0: return bank_index(upper ? 7 : latch_ & 7, 0x4000, addr);
        case 1: return bank_index(upper ? 7 : (latch_ >> 2) & 15, 0x4000, addr);
        case 2: return bank_index(upper ? 15 : latch_ & 15, 0x4000, addr);
        case 3: return bank_index(upper ? latch_ & 15 : 15, 0x4000, addr);
        case 4: return bank_index((latch_ >> 4) & 3, 0x8000, addr);
        case 5: return bank_index(3, 0x8000, addr);
        case 6: return bank_index(upper ? 14 + (slot & 1) :
                                  slot ? latch_ >> 4 : latch_ & 15, 0x2000, addr);
        default: return bank_index(upper ? 14 + (slot & 1) :
                                    slot ? (latch_ >> 4) | 1 : latch_ & 14, 0x2000, addr);
        }
    }

    MemoryMapping cpu_mapping(std::uint16_t addr, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (addr < 0x8000) return Mapper::cpu_mapping(addr, memory, op);
        return {program_ram, prg_index(addr) % prg_capacity_,
                prg_protect_ ? MemoryAccess::Read : MemoryAccess::ReadWrite};
    }

    std::size_t chr_index(std::uint16_t addr) const override {
        if (tgd_mode_ & 0x40) return bank_index(chr_banks_[(addr >> 10) & 7], 0x400, addr);
        const auto bank = !wide_prg_ && !(tgd_mode_ & 0x80) && (mode_ == 0 || mode_ == 2) ? 0 : chr_;
        return bank_index(bank, 0x2000, addr);
    }

    MemoryMapping chr_mapping(std::uint16_t addr, const CartridgeMemory&, MemoryOperation) const override {
        return {pattern_ram, chr_index(addr) % chr_capacity_, mode_ >= 4 ? MemoryAccess::Read : MemoryAccess::ReadWrite};
    }

    Mirror mirror() const override { return mirror_; }
    bool irq() const override { return timer_irq_ || disk_irq_; }

    CpuBusValue cpu_peek(std::uint16_t addr, CpuBusValue mapped) const override {
        if (trainer_init_ && addr >= startup && addr < startup + 6) {
            // JSR trainer; JMP ($FFFC), using the game's current banking.
            const std::array<std::uint8_t, 6> stub{0x20, std::uint8_t(trainer_init_), std::uint8_t(trainer_init_ >> 8),
                                                   0x6c, 0xfc, 0xff};
            return {stub[addr - startup], 0xff};
        }
        if (!venus_) return mapped;
        if (addr >= 0x4400 && addr <= 0x4407) return {chr_banks_[addr & 7], 0xff};
        switch (addr) {
        case 0x440c: return {std::uint8_t(counter_ >> 8), 0xff};
        case 0x440d: return {std::uint8_t(counter_), 0xff};
        case 0x4411: return {tgd_mode_, 0xff};
        case 0x4420: return {chr_banks_[last_chr_slot_], 0xff};
        default: return mapped;
        }
    }

    void write_memory_register(std::uint16_t addr, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (addr >= 0x8000) {
            if (!prg_protect_) return;
            latch_ = value;
            prg_banks_[(addr >> 13) & 3] = value >> 2;
            if (wide_prg_ || (tgd_mode_ & 0x80) || mode_ == 1 || mode_ == 4 || mode_ == 5) chr_ = value & 3;
            else if (mode_ == 3) chr_ = (value >> 4) & 3;
        } else if (addr >= 0x42fc && addr <= 0x42ff) {
            constexpr std::array mirrors{Mirror::Lower, Mirror::Upper, Mirror::Vertical, Mirror::Horizontal};
            mode_ = value >> 5;
            mirror_ = mirrors[((addr & 1) << 1) | ((value >> 4) & 1)];
            prg_protect_ = addr & 2;
        } else if (addr == 0x43fe || addr == 0x43ff) {
            wide_prg_ = !(addr & 1);
            a17_ = value & 0x40;
            chr_ = value & 3;
        } else if (addr == 0x4024) {
            disk_irq_ = false;
        } else if (addr == 0x4025) {
            disk_irq_ = false;
            disk_enabled_ = value & 0x80;
            if (!disk_enabled_ || (value & 0x42)) disk_phase_ = 0;
        } else if (!venus_) {
            if (addr == 0x4100) counter_ = (counter_ & 0xff00) | value;
            if (addr == 0x4101) {
                counter_ = (counter_ & 0xff) | (value << 8);
                counter_enabled_ = value != 0;
                if (!counter_enabled_) timer_irq_ = false;
            }
        } else if (addr >= 0x4400 && addr <= 0x4407) {
            chr_banks_[addr & 7] = value;
        } else if (addr == 0x4411) {
            tgd_mode_ = value;
        } else if (addr == 0x440c || addr == 0x440d) {
            timer_irq_ = false;
            if (addr == 0x440c) {
                target_ = (target_ & 0xff) | (value << 8);
                if (!(value & 0x80)) counter_ = 0x8000;
            } else {
                target_ = (target_ & 0xff00) | value;
            }
        }
    }

    void clock_m2(std::uint64_t) override {
        if (venus_) clock_tgd();
        else if (counter_enabled_ && ++counter_ == 0) timer_irq_ = true;
        if (disk_enabled_) {
            disk_phase_ += 3;
            if (disk_phase_ >= 448) {
                disk_phase_ -= 448;
                disk_irq_ = true;
            }
        }
    }

    void ppu_bus(const PpuBusEvent& event) override {
        if (!venus_) return;
        const bool a12 = event.address & 0x1000;
        if (a12 && !a12_) clock_tgd();
        a12_ = a12;
        if (event.address < 0x2000) last_chr_slot_ = event.address >> 10;
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(mode_, mirror_, prg_protect_, wide_prg_, a17_, a12_, latch_, chr_, last_chr_slot_,
                     tgd_mode_, prg_banks_, chr_banks_, counter_, target_, disk_phase_, counter_enabled_,
                     timer_irq_, disk_enabled_, disk_irq_);
        state.valid &= mode_ < 8 && mirror_ <= Mirror::Upper && chr_ < 4 && last_chr_slot_ < 8 &&
                       disk_phase_ < 448 && std::ranges::all_of(prg_banks_, [](auto bank) { return bank < 64; });
    }

private:
    void apply_trainer(CartridgeMemory& memory, std::uint16_t load, std::span<const std::uint8_t> data,
                       bool nvram_only) const {
        for (std::size_t i = 0; i < data.size(); ++i) {
            const auto addr = static_cast<std::uint16_t>(load + i);
            if (addr < 0x6000) continue;
            auto mapping = cpu_mapping(addr, memory, MemoryOperation::Write);
            if (nvram_only && mapping.region != MemoryRegion::PrgNvram) continue;
            mapping.access = MemoryAccess::Write;
            memory.write(mapping, data[i]);
        }
    }

    void clock_tgd() {
        if ((target_ & 0x8000) && counter_ != 0xffff && ++counter_ == target_) timer_irq_ = true;
    }

    const bool venus_;
    const std::size_t prg_capacity_, chr_capacity_;
    std::vector<std::uint8_t> legacy_trainer_, trainer_;
    std::uint16_t trainer_load_{}, trainer_init_{}, counter_{}, target_{}, disk_phase_{};
    unsigned mode_{};
    Mirror mirror_{};
    std::uint8_t latch_{}, chr_{}, last_chr_slot_{}, tgd_mode_{};
    std::array<std::uint8_t, 4> prg_banks_{};
    std::array<std::uint8_t, 8> chr_banks_{};
    bool prg_protect_{}, wide_prg_{}, a17_{}, a12_{}, counter_enabled_{}, timer_irq_{}, disk_enabled_{}, disk_irq_{};
};
}

std::span<const MapperRegistration> game_doctor_registrations() {
    static constexpr auto entries = [] {
        std::array<MapperRegistration, 16> result{};
        for (unsigned mode = 0; mode < 8; ++mode) {
            result[mode] = {{561, mode}, "Bung Super Game Doctor", make_mapper<GameDoctor>};
            result[mode + 8] = {{562, mode}, "Venus Turbo Game Doctor", make_mapper<GameDoctor>};
        }
        return result;
    }();
    return entries;
}

}
