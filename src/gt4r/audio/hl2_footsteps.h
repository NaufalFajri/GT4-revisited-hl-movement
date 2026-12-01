#pragma once

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace gt4r::audio {

class Hl2Footsteps {
public:
    Hl2Footsteps() = default;
    ~Hl2Footsteps();
    Hl2Footsteps(const Hl2Footsteps&) = delete;
    Hl2Footsteps& operator=(const Hl2Footsteps&) = delete;

    void play(int surface, bool sprinting = false, bool landing = false);
    void stop();

private:
    bool load();

    SDL_AudioStream* stream_ = nullptr;
    std::array<std::array<std::vector<std::uint8_t>, 4>, 4> clips_;
    std::array<unsigned, 4> next_clip_{};
    bool attempted_ = false;
};

} // namespace gt4r::audio
