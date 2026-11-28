#include "snes/snes.hpp"
#include "snes/cartridge.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

extern "C" {
#include "lakesnes/snes.h"
#include "lakesnes/dsp.h"
}

namespace nespole::snes {
namespace {
std::uint64_t hash(std::span<const std::uint8_t> bytes) {
    std::uint64_t result = 14695981039346656037ull;
    for (const auto byte : bytes) result = (result ^ byte) * 1099511628211ull;
    return result;
}
void append(std::vector<std::uint8_t>& out, std::uint64_t n) {
    for (unsigned i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(n >> (i * 8)));
}
std::uint64_t word(std::span<const std::uint8_t> bytes, unsigned base) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= std::uint64_t(bytes[base + i]) << (i * 8);
    return value;
}
constexpr std::uint64_t signature = 0x3153454e534e; // NSNES1
constexpr unsigned state_header_size = 32;
constexpr unsigned component_state_tag = 0x53534e32;
std::uint32_t rgb(std::uint16_t c) {
    const auto expand = [](unsigned x) { return (x << 3) | (x >> 2); };
    return (expand(c & 31) << 16) | (expand((c >> 5) & 31) << 8) | expand((c >> 10) & 31);
}
void handle_state(::Snes* s, StateHandler* archive) {
    snes_handleState(s, archive);
    sh_handleByteArray(archive, s->ppu->pixelBuffer, sizeof(s->ppu->pixelBuffer));
}
bool valid_state(const ::Snes& s, bool pal) {
    const auto& p = *s.ppu;
    const auto& dsp = *s.apu->dsp;
    if (s.palTiming != pal || s.ramAdr >= sizeof(s.ram) || s.vPos >= (pal ? 313 : 263) ||
        (!s.inVblank && s.vPos > 239) || (s.hPos & 1) || s.hPos >= s.nextHoriEvent ||
        (s.nextHoriEvent != 16 && s.nextHoriEvent != 512 && s.nextHoriEvent != 1104 &&
         s.nextHoriEvent != 1360 && s.nextHoriEvent != 1364 && s.nextHoriEvent != 1368) ||
        p.mode >= 8 || p.objSize >= 8 || p.renderOam >= 128 || p.brightness >= 16 ||
        p.fixedColorR >= 32 || p.fixedColorG >= 32 || p.fixedColorB >= 32 ||
        dsp.noiseRate >= 32)
        return false;
    for (const auto& channel : s.dma->channel)
        if (channel.mode >= 8) return false;
    for (const auto& voice : dsp.channel) {
        if (voice.adsrState >= 4 || voice.bufferOffset >= 12 || voice.bufferOffset % 4 != 0)
            return false;
        for (const auto rate : voice.adsrRates)
            if (rate >= 32) return false;
    }
    return true;
}
}

struct Snes::Hardware {
    ::Snes* machine{snes_init()};
    ~Hardware() { snes_free(machine); }
};

Snes::Snes() : hw_(std::make_unique<Hardware>()), pixels_(256 * 224 * 4) {
    hw_->machine->cheatUser = this;
    hw_->machine->cheatHook = [](void* user, std::uint32_t adr, std::uint8_t val) -> std::uint8_t {
        const auto* self = static_cast<const Snes*>(user);
        for (const auto& rule : self->cheats_) {
            if (rule.address == adr && (!rule.compare || *rule.compare == val)) return rule.value;
        }
        return val;
    };
}
Snes::~Snes() = default;

bool Snes::load_rom(std::span<const std::uint8_t> bytes, std::string& error) {
    const auto header = inspect_rom(bytes);
    if (header.mapping == Mapping{}) { error = "Missing or invalid SNES cartridge header"; return false; }
    if (header.unsupported) { error = std::string("Unsupported SNES chip: ") + header.unsupported; return false; }
    bytes = bytes.subspan(header.offset);
    std::vector<std::uint8_t> image(bytes.begin(), bytes.end());
    image.reserve(std::bit_ceil(image.size()));
    while (!std::has_single_bit(image.size())) {
        const auto length = image.size();
        const auto share = length & (~length + 1);
        image.resize(length + share);
        std::copy_n(image.data() + length - share, share, image.data() + length);
    }
    auto* s = hw_->machine;
    cart_load(s->cart, static_cast<int>(header.mapping), image.data(), static_cast<int>(image.size()), header.ram_size, header.battery);
    s->palTiming = header.pal;
    s->ramFill = 0;
    identity_ = hash(bytes);
    power();
    error.clear();
    return true;
}

double Snes::frame_rate() const { return hw_->machine->palTiming ? 50.00698 : 60.09881; }
void Snes::power() { restart(true); }
void Snes::reset() { restart(false); }
void Snes::restart(bool hard) {
    auto* s = hw_->machine;
    if (!s->cart->rom) return;
    snes_reset(s, hard);
    frames_ = 0;
    set_audio_mute(mute_);
    samples_.clear();
    video();
}

void Snes::set_cheats(std::span<const CheatRule> cheats) {
    cheats_.clear();
    for (const auto& rule : cheats) {
        if (rule.enabled) cheats_.push_back(rule);
    }
}

void Snes::run_frame(const InstructionHook& hook) {
    samples_.clear();
    auto* s = hw_->machine;
    if (!s->cart->rom) return;
    const auto apply_ram_cheats = [&] {
        for (const auto& rule : cheats_) {
            if (rule.kind == CheatKind::RamOverride) {
                if (rule.address >= 0x7e0000 && rule.address < 0x800000)
                    s->ram[rule.address - 0x7e0000] = rule.value;
                else if (((rule.address >> 16) & 0x7f) < 0x40 && (rule.address & 0xffff) < 0x2000)
                    s->ram[rule.address & 0x1fff] = rule.value;
            }
        }
    };
    apply_ram_cheats();
    const auto cursor = s->apu->dsp->sampleOffset;
    const auto frame = s->frames;
    do {
        if (hook && !hook(debug_state())) { audio(cursor); return; }
        snes_runCpuCycle(s);
    } while (!s->inVblank || (s->frames == frame && frames_ != 0));
    apply_ram_cheats();
    ++frames_;
    video();
    audio(cursor);
}

void Snes::step(Step unit) {
    if (unit == Step::Frame) { run_frame(); return; }
    auto* s = hw_->machine;
    if (!s->cart->rom) return;
    const auto cursor = s->apu->dsp->sampleOffset;
    const auto line = s->vPos;
    const auto frame = s->frames;
    const bool in_blank = s->inVblank;
    do { snes_runCpuCycle(s); } while (unit == Step::Scanline && s->vPos == line && s->frames == frame);
    if (s->inVblank && (!in_blank || s->frames != frame)) { ++frames_; video(); }
    audio(cursor);
}

void Snes::video() {
    const auto* ppu = hw_->machine->ppu;
    width_ = ppu->frameHires ? 512 : 256;
    height_ = ppu->frameOverscan ? 239 : 224;
    pixels_.resize(width_ * height_ * 4);
    const int field = ppu->evenFrame ? 0 : 239;
    for (int y = 0; y < height_; ++y) {
        const auto source = ppu->pixelBuffer + (y + field) * 2048;
        const auto previous = ppu->pixelBuffer + (y + 239 - field) * 2048;
        auto* dest = pixels_.data() + y * width_ * 4;
        for (int x = 0; x < width_; ++x) {
            const auto offset = width_ == 256 ? x * 8 + 4 : x * 4;
            for (int c = 0; c < 3; ++c) {
                const auto index = offset + 2 - c;
                dest[x * 4 + c] = ppu->frameInterlace ? (source[index] + previous[index] + 1) / 2 : source[index];
            }
            dest[x * 4 + 3] = 255;
        }
    }
}

void Snes::audio(std::uint16_t cursor) {
    auto* s = hw_->machine;
    apu_runCycles(s->apu);
    const auto& dsp = *s->apu->dsp;
    const auto count = std::min<unsigned>(std::uint16_t(dsp.sampleOffset - cursor), 2048);
    samples_.resize(count * 2);
    const auto start = dsp.sampleOffset - count;
    for (unsigned i = 0; i < count; ++i) {
        const auto index = ((start + i) & 2047) * 2;
        samples_[i * 2] = dsp.sampleBuffer[index] / 32768.f;
        samples_[i * 2 + 1] = dsp.sampleBuffer[index + 1] / 32768.f;
    }
}

void Snes::set_input(unsigned port, std::uint16_t mask) {
    auto* s = hw_->machine;
    if (port < 2 && s->cart->rom)
        (port ? s->input2 : s->input1)->currentState = mask & 0xfff;
}

void Snes::set_port_device(unsigned port, SnesPortDevice dev) {
    auto* s = hw_->machine;
    if (port < 2) {
        auto* in = port ? s->input2 : s->input1;
        in->type = static_cast<std::uint8_t>(dev);
    }
}

SnesPortDevice Snes::port_device(unsigned port) const {
    const auto* s = hw_->machine;
    if (port >= 2) return SnesPortDevice::Unplugged;
    return static_cast<SnesPortDevice>((port ? s->input2 : s->input1)->type);
}

void Snes::set_pointer(int x, int y, int dx, int dy, std::uint8_t buttons) {
    auto* s = hw_->machine;
    for (auto* in : {s->input1, s->input2}) {
        in->pointerX = static_cast<std::int16_t>(x);
        in->pointerY = static_cast<std::int16_t>(y);
        in->deltaX = static_cast<std::int16_t>(std::clamp(in->deltaX + dx, -127, 127));
        in->deltaY = static_cast<std::int16_t>(std::clamp(in->deltaY + dy, -127, 127));
        in->extraButtons = buttons;
    }
}

DebugState Snes::debug_state() const {
    const auto* s = hw_->machine;
    if (!s->cart->rom) return {};
    const auto& c = *s->cpu;
    const auto status = std::uint8_t((c.n << 7) | (c.v << 6) | (c.mf << 5) | (c.xf << 4) |
                                      (c.d << 3) | (c.i << 2) | (c.z << 1) | c.c);
    return {(std::uint32_t(c.k) << 16) | c.pc, c.a,c.x,c.y,c.sp,status,s->cycles,frames_,s->vPos,
            snes_hDot(s),c.dp,c.db,c.k,c.e,c.mf,c.xf};
}

std::uint8_t Snes::peek(std::uint32_t address) const {
    const auto* s = hw_->machine;
    if (!s->cart->rom) return 0;
    const auto bank = std::uint8_t(address >> 16);
    const auto lo = std::uint16_t(address);
    if (bank == 0x7e || bank == 0x7f) return s->ram[((bank & 1) << 16) | lo];
    if ((bank & 0x7f) < 0x40) {
        if (lo < 0x2000) return s->ram[lo];
        if (lo == 0x2180) return s->ram[s->ramAdr];
        if (lo >= 0x2140 && lo < 0x2180) return s->apu->outPorts[lo & 3];
        if (lo == 0x4214) return s->divideResult & 255;
        if (lo == 0x4215) return s->divideResult >> 8;
        if (lo == 0x4216) return s->multiplyResult & 255;
        if (lo == 0x4217) return s->multiplyResult >> 8;
        if (lo >= 0x4218 && lo < 0x4220) return s->portAutoRead[(lo - 0x4218) / 2] >> ((lo & 1) * 8);
        if (lo >= 0x4300 && lo < 0x4380) return dma_read(s->dma, lo);
    }
    return cart_read(s->cart,bank,lo);
}

std::uint8_t Snes::debug_read(MemorySpace space, std::uint32_t a) const {
    const auto* s = hw_->machine;
    if (!s->cart->rom) return 0;
    const auto* p = s->ppu;
    const auto byte = [a](std::uint16_t data) { return std::uint8_t(data >> ((a & 1) * 8)); };
    switch (space) {
    case MemorySpace::Cpu: return peek(a);
    case MemorySpace::Wram: return a < 0x20000 ? s->ram[a] : 0;
    case MemorySpace::Aram: return a < 0x10000 ? s->apu->ram[a] : 0;
    case MemorySpace::Ppu: return a < 0x10000 ? byte(p->vram[a / 2]) : 0;
    case MemorySpace::Palette: return a < 0x200 ? byte(p->cgram[a / 2]) : 0;
    case MemorySpace::Oam: return a < 0x200 ? byte(p->oam[a / 2]) : a < 0x220 ? p->highOam[a - 0x200] : 0;
    }
    return 0;
}

bool Snes::debug_write(MemorySpace space, std::uint32_t a, std::uint8_t value) {
    auto* s = hw_->machine;
    if (!s->cart->rom) return false;
    auto& p = *s->ppu;
    const auto put = [a](std::uint16_t& data, std::uint8_t v) {
        const auto shift = (a & 1) * 8;
        data = (data & ~(255 << shift)) | (v << shift);
    };
    switch (space) {
    case MemorySpace::Cpu:
        if (a >= 0x7e0000 && a < 0x800000) s->ram[a - 0x7e0000] = value;
        else if (((a >> 16) & 0x7f) < 0x40 && (a & 0xffff) < 0x2000) s->ram[a & 0x1fff] = value;
        else return false;
        return true;
    case MemorySpace::Wram: if (a < 0x20000) { s->ram[a] = value; return true; } break;
    case MemorySpace::Aram: if (a < 0x10000) { s->apu->ram[a] = value; return true; } break;
    case MemorySpace::Ppu: if (a < 0x10000) { put(p.vram[a / 2],value); return true; } break;
    case MemorySpace::Palette: if (a < 0x200) { put(p.cgram[a / 2],value & (a & 1 ? 127 : 255)); return true; } break;
    case MemorySpace::Oam:
        if (a < 0x200) { put(p.oam[a / 2],value); return true; }
        if (a < 0x220) { p.highOam[a - 0x200] = value; return true; }
        break;
    }
    return false;
}

unsigned Snes::mapper() const { return hw_->machine->cart->type; }
VideoDebug Snes::video_debug() const {
    if (!mapper()) return {};
    const auto& p = *hw_->machine->ppu;
    constexpr unsigned depth[8][4]{{2,2,2,2},{4,4,2,0},{4,4,0,0},{8,4,0,0},
                                    {8,2,0,0},{4,2,0,0},{4,0,0,0},{8,8,0,0}};
    VideoDebug state{p.bgLayer[0].hScroll,p.bgLayer[0].vScroll,unsigned(p.bgLayer[0].tileAdr * 2),p.mode};
    for (unsigned i = 0; i < 4; ++i) {
        const auto& bg = p.bgLayer[i];
        state.layers[i] = {bg.hScroll,bg.vScroll,unsigned(bg.tilemapAdr * 2),unsigned(bg.tileAdr * 2),
                           depth[p.mode][i],bg.tilemapWider ? 64u : 32u,bg.tilemapHigher ? 64u : 32u,bg.bigTiles};
    }
    return state;
}
std::uint32_t Snes::palette_color(std::uint8_t i) const {
    return mapper() ? rgb(hw_->machine->ppu->cgram[i]) : 0;
}
std::array<AudioChannel, 8> Snes::audio_channels() const {
    std::array<AudioChannel, 8> result{};
    if (!mapper()) return result;
    const auto& dsp = *hw_->machine->apu->dsp;
    for (unsigned i = 0; i < 8; ++i) {
        const auto& voice = dsp.channel[i];
        const auto gain = std::max(std::abs(int(voice.volumeL)),std::abs(int(voice.volumeR))) / 128.f;
        result[i] = {std::abs(voice.sampleOut / 32768.f) * gain,voice.pitch,voice.gain};
    }
    return result;
}
void Snes::set_audio_mute(std::uint8_t mask) {
    mute_ = mask;
    hw_->machine->apu->dsp->hostMute = mask;
}
void Snes::set_video_layers(bool background, bool sprites) {
    hw_->machine->ppu->hostHiddenLayers = (background ? 0 : 0x0f) | (sprites ? 0 : 0x10);
}
std::span<const std::uint8_t> Snes::battery_ram() const {
    const auto* cart = hw_->machine->cart;
    return cart->hasBattery ? std::span<const std::uint8_t>(cart->ram,cart->ramSize) : std::span<const std::uint8_t>();
}
bool Snes::load_battery(std::span<const std::uint8_t> data) {
    auto* cart = hw_->machine->cart;
    if (!cart->hasBattery || data.size() != cart->ramSize) return false;
    std::copy(data.begin(),data.end(),cart->ram);
    return true;
}

std::vector<std::uint8_t> Snes::save_state() const {
    if (!mapper()) return {};
    std::unique_ptr<StateHandler, decltype(&sh_free)> archive(sh_init(true,nullptr,0),sh_free);
    handle_state(hw_->machine, archive.get());
    std::vector<std::uint8_t> bytes;
    bytes.reserve(state_header_size + archive->offset + 8);
    append(bytes,signature);
    append(bytes,identity_);
    append(bytes,frames_);
    append(bytes,(std::uint64_t(component_state_tag) << 32) | unsigned(archive->offset));
    bytes.insert(bytes.end(),archive->data,archive->data + archive->offset);
    append(bytes,hash(bytes));
    return bytes;
}
bool Snes::load_state(std::span<const std::uint8_t> bytes, std::string& error) {
    if (!mapper() || bytes.size() < state_header_size + 8 || word(bytes,0) != signature ||
        word(bytes,8) != identity_ || unsigned(word(bytes,24) >> 32) != component_state_tag) {
        error = "Save state belongs to another cartridge or version";
        return false;
    }
    const auto length = static_cast<unsigned>(word(bytes,24));
    if (length != bytes.size() - state_header_size - 8 || length > 3 * 1024 * 1024 ||
        word(bytes,state_header_size + length) != hash(bytes.first(state_header_size + length)) ||
        save_state().size() != bytes.size()) {
        error = "Damaged SNES save state";
        return false;
    }
    std::unique_ptr<StateHandler, decltype(&sh_free)> archive(sh_init(false,bytes.data() + state_header_size,length),sh_free);
    Hardware candidate;
    const auto* cart = hw_->machine->cart;
    cart_load(candidate.machine->cart,cart->type,cart->rom,cart->romSize,cart->ramSize,cart->hasBattery);
    handle_state(candidate.machine, archive.get());
    if (!valid_state(*candidate.machine, hw_->machine->palTiming)) {
        error = "SNES save state contains out-of-range hardware values";
        return false;
    }
    archive->offset = 0;
    handle_state(hw_->machine, archive.get());
    frames_ = word(bytes,16);
    set_audio_mute(mute_);
    samples_.clear();
    video();
    error.clear();
    return true;
}
}
