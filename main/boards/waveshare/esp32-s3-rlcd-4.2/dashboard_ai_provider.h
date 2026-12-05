#pragma once

#include <functional>
#include <memory>
#include <string_view>

struct AudioStreamPacket;

namespace dashboard_ai {

enum class ProviderEvent { Pairing, Transcript, ReplyText, ReplyStarted, ReplyEnded, Disconnected };

class Provider {
public:
    struct Callbacks {
        std::function<void(ProviderEvent, std::string_view)> event;
        std::function<void(std::unique_ptr<AudioStreamPacket>)> audio;
        std::function<bool()> cancelled;
    };

    virtual ~Provider() = default;
    virtual bool Start(const Callbacks& callbacks) = 0;
    virtual void BeginInput() = 0;
    virtual bool SendAudio(std::unique_ptr<AudioStreamPacket> packet) = 0;
    virtual void FinishInput() = 0;
    virtual void Close() = 0;
};

std::unique_ptr<Provider> CreateXiaozhiProvider();

}  // namespace dashboard_ai
