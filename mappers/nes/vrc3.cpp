#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <optional>

namespace nespole::nes {
namespace {

class Vrc3 final : public CloneableMapper<Vrc3> {
public:
    explicit Vrc3(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        prg_bank_ = 0;
        latch_ = counter_ = 0;
        enabled_ = enabled_after_ack_ = byte_mode_ = pending_ = false;
        write_.reset();
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? prg_bank_ : prg_size_ / 0x4000 - 1, 0x4000, a);
    }

    bool legacy_work_ram() const override { return true; }
    bool irq() const override { return pending_; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const unsigned reg = (a >> 12) & 7;
        if (reg == 7) prg_bank_ = value & 7;
        else if (reg != 6) write_ = RegisterWrite{reg, value};
    }

    void clock_m2(std::uint64_t) override {
        clock_counter();
        // Like the VRC4, register writes take effect after the counter tick on the write cycle.
        if (!write_) return;
        const auto [reg, value] = *write_;
        write_.reset();
        if (reg < 4) {
            const unsigned shift = 4 * reg;
            latch_ = std::uint16_t((latch_ & ~(15u << shift)) | ((value & 15u) << shift));
        } else if (reg == 4) {
            enabled_after_ack_ = value & 1;
            enabled_ = value & 2;
            byte_mode_ = value & 4;
            if (enabled_) counter_ = latch_;
            pending_ = false;
        } else {
            enabled_ = enabled_after_ack_;
            pending_ = false;
        }
    }

private:
    struct RegisterWrite {
        unsigned reg;
        std::uint8_t value;
    };

    void clock_counter() {
        if (!enabled_) return;
        if (byte_mode_) {
            // Only the low byte counts; its overflow reloads just the low byte of the latch.
            if ((counter_ & 0xff) == 0xff) {
                counter_ = std::uint16_t((counter_ & 0xff00) | (latch_ & 0xff));
                pending_ = true;
            } else ++counter_;
        } else if (counter_ == 0xffff) {
            counter_ = latch_;
            pending_ = true;
        } else ++counter_;
    }

    void sync_state(StateArchive& state) override {
        state.fields(prg_bank_, latch_, counter_, enabled_, enabled_after_ack_, byte_mode_, pending_);
        state.valid &= prg_bank_ < 8;
    }

    std::uint8_t prg_bank_{};
    std::uint16_t latch_{}, counter_{};
    bool enabled_{}, enabled_after_ack_{}, byte_mode_{}, pending_{};
    std::optional<RegisterWrite> write_;
};

}

std::span<const MapperRegistration> vrc3_registrations() {
    static constexpr MapperRegistration entries[]{
        {{73, 0}, "VRC3", make_mapper<Vrc3>},
    };
    return entries;
}

}
