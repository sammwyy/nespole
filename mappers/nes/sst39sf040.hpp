#pragma once

#include "nes/parallel_flash.hpp"

namespace nespole::nes {

class Sst39sf040 final : public ParallelFlash {
public:
    Sst39sf040() : ParallelFlash({0xbf, 0xb7, 0x1000, 0x7fff, 0x5555, 0x2aaa, 0x1ff}) {}
};

}
