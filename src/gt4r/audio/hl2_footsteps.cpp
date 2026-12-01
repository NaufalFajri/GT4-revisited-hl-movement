#include "gt4r/audio/hl2_footsteps.h"

#include "base/log.h"

#include <algorithm>
#include <string>

namespace gt4r::audio {

namespace {

constexpr std::array<const char*, 4> kFamilies = {"concrete", "dirt", "grass", "gravel"};

int family(int surface) {
    switch (surface) {
    case 2: return 1;
    case 3:
    case 6: return 2;
    case 4: return 3;
    default: return 0;
    }
}

} // namespace

Hl2Footsteps::~Hl2Footsteps() {
    if (stream_) SDL_DestroyAudioStream(stream_);
}

bool Hl2Footsteps::load() {
    attempted_ = true;
    const char* configured = SDL_getenv("GT4R_HL2_SOUNDS");
    const std::filesystem::path root = configured && *configured ? configured : "hl2";
    const SDL_AudioSpec output{SDL_AUDIO_S16, 2, 48000};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &output, nullptr, nullptr);
    if (!stream_) {
        LOG_ERROR("HL2 footsteps audio unavailable: %s", SDL_GetError());
        return false;
    }
    const SDL_AudioSpec target{SDL_AUDIO_S16, 2, 48000};
    bool any = false;
    for (size_t f = 0; f < kFamilies.size(); ++f) {
        for (size_t n = 0; n < clips_[f].size(); ++n) {
            const std::filesystem::path path = root / (std::string(kFamilies[f]) + std::to_string(n + 1) + ".wav");
            SDL_AudioSpec source{};
            Uint8* wav = nullptr;
            Uint32 wav_size = 0;
            if (!SDL_LoadWAV(path.string().c_str(), &source, &wav, &wav_size)) {
                LOG_WARN("HL2 footstep file unavailable (%s): %s", path.string().c_str(), SDL_GetError());
                continue;
            }
            SDL_AudioStream* conversion = SDL_CreateAudioStream(&source, &target);
            if (!conversion) {
                LOG_ERROR("HL2 footstep conversion unavailable (%s): %s", path.string().c_str(), SDL_GetError());
                SDL_free(wav);
                continue;
            }
            bool ok = SDL_PutAudioStreamData(conversion, wav, int(wav_size));
            ok = SDL_FlushAudioStream(conversion) && ok;
            SDL_free(wav);
            const int available = SDL_GetAudioStreamAvailable(conversion);
            if (ok && available > 0) {
                std::vector<std::uint8_t>& pcm = clips_[f][n];
                pcm.resize(size_t(available));
                ok = SDL_GetAudioStreamData(conversion, pcm.data(), available) == available;
                if (!ok) pcm.clear();
            }
            SDL_DestroyAudioStream(conversion);
            if (ok && !clips_[f][n].empty()) any = true;
            else LOG_WARN("HL2 footstep file could not be decoded (%s)", path.string().c_str());
        }
    }
    if (!any) LOG_ERROR("No HL2 footstep WAV files found in %s", root.string().c_str());
    return any;
}

void Hl2Footsteps::play(int surface, bool sprinting, bool landing) {
    if (!attempted_ && !load()) return;
    if (!stream_) return;
    SDL_SetAudioStreamGain(stream_, landing ? 0.95f : sprinting ? 0.9f : 0.7f);
    const size_t f = size_t(family(surface));
    for (size_t offset = 0; offset < clips_[f].size(); ++offset) {
        const size_t n = (next_clip_[f] + offset) % clips_[f].size();
        const std::vector<std::uint8_t>& pcm = clips_[f][n];
        if (pcm.empty()) continue;
        if (!SDL_PutAudioStreamData(stream_, pcm.data(), int(pcm.size()))) {
            LOG_ERROR("HL2 footstep playback failed: %s", SDL_GetError());
            return;
        }
        SDL_ResumeAudioStreamDevice(stream_);
        next_clip_[f] = unsigned((n + 1) % clips_[f].size());
        return;
    }
}

void Hl2Footsteps::stop() {
    if (!stream_) return;
    if (!SDL_PauseAudioStreamDevice(stream_)) LOG_ERROR("HL2 footsteps pause failed: %s", SDL_GetError());
    if (!SDL_ClearAudioStream(stream_)) LOG_ERROR("HL2 footsteps clear failed: %s", SDL_GetError());
}

} // namespace gt4r::audio
