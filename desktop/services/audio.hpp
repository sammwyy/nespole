#pragma once

#include <memory>
#include <span>

namespace nespole::gui {
class Audio {
public:
    explicit Audio(bool null_device);
    ~Audio();
    void push(std::span<const float>, unsigned channels);
    void flush();
    void control(float volume, float speed, unsigned sample_rate);
    float fill() const;
    const char* backend() const;
private:
    struct Device;
    std::unique_ptr<Device> device_;
};
}
