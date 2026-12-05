#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE && !CONFIG_WAVESHARE_RLCD_AUDIO_DIAGNOSTICS

#include "dashboard_ai_provider.h"

#include <esp_log.h>

#include "ota.h"
#include "websocket_protocol.h"

namespace dashboard_ai {
namespace {

constexpr char kTag[] = "xiaozhi_ai";

std::string_view Field(const cJSON* root, const char* name) {
    const auto* item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsString(item) ? item->valuestring : "";
}

class XiaozhiProvider final : public Provider {
public:
    bool Start(const Callbacks& callbacks) override {
        Ota provisioning;
        // Use the official device discovery/activation API for credentials. Never apply its
        // firmware update or clock offset to the dashboard, or advertise upstream MCP tools.
        auto discover = [&] { return provisioning.CheckVersion(false, false).has_value(); };
        if (!discover() || callbacks.cancelled()) {
            return false;
        }
        if (provisioning.HasActivationChallenge()) {
            const auto result = provisioning.Activate();
            if (callbacks.cancelled()) {
                return false;
            }
            if (result == ESP_ERR_TIMEOUT && provisioning.HasActivationCode()) {
                callbacks.event(ProviderEvent::Pairing, provisioning.GetActivationCode());
                return false;
            }
            if (result != ESP_OK || !discover() || callbacks.cancelled()) {
                return false;
            }
        }
        if (provisioning.HasActivationCode()) {
            callbacks.event(ProviderEvent::Pairing, provisioning.GetActivationCode());
            return false;
        }
        if (!provisioning.HasWebsocketConfig()) {
            ESP_LOGW(kTag, "Xiaozhi did not provide WebSocket settings");
            return false;
        }

        // Wi-Fi can reply to pings in the receive task. This also keeps socket ownership
        // local to the conversation task, so Close waits for the receive callbacks to finish.
        socket_ = std::make_unique<WebsocketProtocol>(
            WebsocketProtocol::Options{.advertise_capabilities = false, .defer_pong = false});
        socket_->OnIncomingAudio(callbacks.audio);
        socket_->OnAudioChannelClosed(
            [event = callbacks.event] { event(ProviderEvent::Disconnected, {}); });
        socket_->OnNetworkError([event = callbacks.event](const std::string&) {
            event(ProviderEvent::Disconnected, {});
        });
        socket_->OnIncomingJson([event = callbacks.event](const cJSON* root) {
            const auto type = Field(root, "type");
            if (type == "stt") {
                event(ProviderEvent::Transcript, Field(root, "text"));
            } else if (type == "tts") {
                const auto state = Field(root, "state");
                if (state == "start") {
                    event(ProviderEvent::ReplyStarted, {});
                } else if (state == "sentence_start") {
                    event(ProviderEvent::ReplyText, Field(root, "text"));
                } else if (state == "stop") {
                    event(ProviderEvent::ReplyEnded, {});
                }
            }
        });
        if (!socket_->Start() || !socket_->OpenAudioChannel() || callbacks.cancelled()) {
            return false;
        }
        return true;
    }

    bool SendAudio(std::unique_ptr<AudioStreamPacket> packet) override {
        return socket_->SendAudio(std::move(packet));
    }

    void BeginInput() override { socket_->SendStartListening(kListeningModeManualStop); }

    void FinishInput() override { socket_->SendStopListening(); }

    void Close() override {
        if (socket_) {
            socket_->CloseAudioChannel();
            socket_.reset();
        }
    }

private:
    std::unique_ptr<WebsocketProtocol> socket_;
};

}  // namespace

std::unique_ptr<Provider> CreateXiaozhiProvider() { return std::make_unique<XiaozhiProvider>(); }

}  // namespace dashboard_ai

#endif
