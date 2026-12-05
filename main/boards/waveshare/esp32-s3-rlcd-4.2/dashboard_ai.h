#pragma once

#include <array>
#include <cstdint>
#include <string>

class Application;

namespace dashboard_ai {

enum class Phase { Idle, Connecting, Listening, Thinking, Speaking, Done, Pairing, Failed };

struct View {
    Phase phase = Phase::Idle;
    std::string transcript;
    std::string reply;
    std::string pairing;
    struct Caption {
        size_t offset;
        uint32_t playback_ms;
    };
    std::array<Caption, 32> captions{};
    size_t caption_count = 0;
    int64_t transcript_at_ms = 0;
    int64_t finished_at_ms = 0;
    uint32_t playback_ms = 0;
    unsigned level = 0;
    uint32_t revision = 0;
};

void Initialize(Application& app);
void Start();
void Submit();
void Cancel();
void Skip();
View Latest();

}  // namespace dashboard_ai
